/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <86box/spd_profile.h>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSaveFile>
#include <QVBoxLayout>

namespace Expansion::Memory {

using Profiles = QMap<int, QByteArray>; // EEPROM address minus SPD_BASE_ADDR

inline int spdSlot(int mask, int index)
{
    for (int i = 0; i < SPD_MAX_SLOTS; ++i)
        if ((mask & (1 << i)) && index-- == 0)
            return i;
    return -1;
}

inline int applyProfile(spd_t &module, const QByteArray &image)
{
    if (image.size() != SPD_DATA_SIZE) return SPD_BAD_SIZE;
    return spd_apply_dump(&module, reinterpret_cast<const uint8_t *>(image.constData()));
}

class SpdEditor : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(SpdEditor)
public:
    SpdEditor(QWidget *parent, const QString &title, const spd_t &module, const QByteArray &profile)
        : QDialog(parent), generated(module)
    {
        setWindowTitle(title);
        auto *layout = new QVBoxLayout(this);
        summary = new QLabel;
        layout->addWidget(summary);
        auto *identity = new QGroupBox(tr("Module"));
        auto *form = new QFormLayout(identity);
        layout->addWidget(identity);
        part = new QLineEdit;
        part->setObjectName("spdPart");
        part->setMaxLength(18);
        part->setValidator(new QRegularExpressionValidator(QRegularExpression("[ -~]*"), part));
        form->addRow(tr("Part number:"), part);
        auto hex = [&](const QString &label, int offset, int bytes) {
            auto *field = new QLineEdit;
            field->setObjectName("spdHex" + QString::number(offset));
            field->setMaxLength(bytes * 2);
            field->setValidator(new QRegularExpressionValidator(
                QRegularExpression(QString("[a-fA-F0-9]{%1}").arg(bytes * 2)), field));
            form->addRow(label, field);
            fields.insert(offset, field);
        };
        hex(tr("Manufacturer (JEDEC hex):"), 64, 8);
        hex(tr("Serial number (hex):"), 95, 4);
        hex(tr("Year / week (hex):"), 93, 2);

        auto *timing = new QGroupBox(tr("Timings"));
        form = new QFormLayout(timing);
        layout->addWidget(timing);
        auto time = [&](const QString &label, int offset, bool decimal = false) {
            auto *field = new QDoubleSpinBox;
            field->setObjectName("spdTime" + QString::number(offset));
            field->setDecimals(decimal ? 1 : 0);
            field->setRange(0, decimal ? 15.9 : 255);
            field->setSingleStep(decimal ? 0.1 : 1);
            field->setSuffix(tr(" ns"));
            form->addRow(label, field);
            times.insert(offset, field);
        };
        if (generated.data[2] == SPD_TYPE_SDRAM) {
            hex(tr("CAS latency mask (hex):"), 18, 1);
            time("tCLK", 9, true);
            time("tRP", 27);
            time("tRRD", 28);
            time("tRCD", 29);
            time("tRAS", 30);
        } else {
            time("tRAC", 9);
            time("tCAC", 10);
        }

        auto *actions = new QHBoxLayout;
        auto *load = new QPushButton(tr("Import…"));
        auto *save = new QPushButton(tr("Export…"));
        auto *reset = new QPushButton(tr("Reset"));
        actions->addWidget(load);
        actions->addWidget(save);
        actions->addStretch();
        actions->addWidget(reset);
        layout->addLayout(actions);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        layout->addWidget(buttons);
        buttons->button(QDialogButtonBox::Ok)->setDefault(true);
        connect(reset, &QPushButton::clicked, this, [this] { display(defaults()); });
        connect(load, &QPushButton::clicked, this, [this] {
            const auto path = QFileDialog::getOpenFileName(this, tr("Import SPD"), {}, tr("SPD images (*.bin *.spd);;All files (*)"));
            if (!path.isEmpty()) importFile(path);
        });
        connect(save, &QPushButton::clicked, this, [this] {
            const auto data = image();
            if (data.isEmpty()) return;
            const auto path = QFileDialog::getSaveFileName(this, tr("Export SPD"), "spd.bin", tr("SPD images (*.bin *.spd)"));
            if (!path.isEmpty()) exportFile(path, data);
        });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, this, [this] {
            const auto data = image();
            if (data.isEmpty()) return;
            resultImage = data == defaults() ? QByteArray() : data;
            accept();
        });
        auto check = generated;
        display(applyProfile(check, profile) == SPD_OK ? profile : defaults());
    }

    QByteArray resultImage;

private:
    spd_t generated;
    QByteArray original;
    QLabel *summary;
    QLineEdit *part;
    QMap<int, QLineEdit *> fields;
    QMap<int, QDoubleSpinBox *> times;

    QByteArray defaults() const
    {
        return QByteArray(reinterpret_cast<const char *>(generated.data), SPD_DATA_SIZE);
    }

    bool error(const QString &message)
    {
        QMessageBox::warning(this, tr("SPD"), message);
        return false;
    }

    bool importFile(const QString &path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return error(file.errorString());
        auto data = file.read(SPD_DATA_SIZE + 1);
        if (file.error() != QFileDevice::NoError) return error(file.errorString());
        if (data.size() == 128) data.append(128, '\0');
        else if (data.size() != SPD_DATA_SIZE) return error(tr("Select a 128- or 256-byte SPD image."));
        auto check = generated;
        switch (applyProfile(check, data)) {
            case SPD_BAD_CHECKSUM: return error(tr("Invalid SPD checksum."));
            case SPD_BAD_TYPE: return error(tr("The memory type does not match this DIMM."));
            case SPD_BAD_WIDTH: return error(tr("The data width or ECC setting does not match this DIMM."));
            case SPD_BAD_SIZE: return error(tr("Select an image with one or two ranks totaling %1 MB.").arg(generated.size));
        }
        display(data);
        return true;
    }

    bool exportFile(const QString &path, const QByteArray &data)
    {
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
            return error(file.errorString());
        return true;
    }

    static int tenths(int byte) { return (byte >> 4) * 10 + (byte & 15); }

    void display(const QByteArray &data)
    {
        original = data;
        summary->setText(tr("%1 MB · %2 · %3-bit · Ranks: %4").arg(generated.size)
            .arg(generated.data[2] == SPD_TYPE_SDRAM ? "SDRAM" : "EDO")
            .arg(generated.data[6]).arg(uint8_t(data[5])));
        part->setText(QString::fromLatin1(data.mid(73, 18).split('\0').first()).trimmed());
        for (auto it = fields.cbegin(); it != fields.cend(); ++it)
            it.value()->setText(QString::fromLatin1(data.mid(it.key(), it.value()->maxLength()/2).toHex().toUpper()));
        for (auto it = times.cbegin(); it != times.cend(); ++it) {
            const auto byte = uint8_t(data[it.key()]);
            it.value()->setValue(it.value()->decimals() ? tenths(byte)/10.0 : byte);
        }
    }

    QByteArray image()
    {
        QByteArray data = original;
        if (part->isModified()) data.replace(73, 18, part->text().toLatin1().leftJustified(18, ' '));
        for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
            auto *field = it.value();
            if (!field->hasAcceptableInput()) {
                error(tr("Enter %1 hexadecimal digits.").arg(field->maxLength()));
                field->setFocus();
                return {};
            }
            const auto bytes = QByteArray::fromHex(field->text().toLatin1());
            data.replace(it.key(), bytes.size(), bytes);
        }
        for (auto it = times.cbegin(); it != times.cend(); ++it) {
            const auto *field = it.value();
            const int pos = it.key();
            if (field->decimals()) {
                const int t = qRound(field->value()*10);
                if (t != qMin(159, tenths(uint8_t(original[pos])))) data[pos] = char((t/10 << 4) | (t%10));
            } else data[pos] = char(int(field->value()));
        }
        auto sum = [](const QByteArray &bytes, int count) {
            uint8_t s = 0;
            for (int i = 0; i < count; ++i) s += uint8_t(bytes[i]);
            return char(s);
        };
        data[63] = sum(data, 63);
        // Only generated profiles use the extra 86Box checksum. Byte 255
        // belongs to the vendor on imported EEPROMs.
        if (original == defaults() || (original.mid(129,126) == QByteArray(126, '\0') &&
                                       original.at(255) == sum(original,129)))
            data[255] = sum(data, 129);
        return data;
    }
};
} // namespace Expansion::Memory
