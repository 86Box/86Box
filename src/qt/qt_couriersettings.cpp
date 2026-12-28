/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Editor for the settings a built-in Courier modem has stored.
 *
 *          These are what AT&W saves, in the modem's own format. The names
 *          of the options are those of the firmware's help screens.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#include "qt_couriersettings.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSaveFile>
#include <QStringBuilder>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

#include "qt_preferences.hpp"
#include "qt_util.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/nvr.h>
}
#include <86box/char_courier.h>
#include <86box/char_courier_board.h>

#include "../char/courier/courieremulib.h"

static uint8_t *
bytes(QByteArray &image)
{
    return reinterpret_cast<uint8_t *>(image.data());
}

static const uint8_t *
bytes(const QByteArray &image)
{
    return reinterpret_cast<const uint8_t *>(image.constData());
}

static QByteArray
factorySettings(int size)
{
    QByteArray image(size, 0);
    courier_settings_factory(bytes(image), image.size());
    return image;
}

static QString
fileName(int port, bool imodem)
{
    char name[32];
    COURIER_NVR_NAME(name, port, imodem);
    return QString::fromUtf8(nvr_path(name));
}

QByteArray
CourierSettings::load(int port, bool imodem)
{
    const int size = imodem ? COURIER_IMODEM_SETTINGS_SIZE : COURIER_SETTINGS_SIZE;
    QFile     file(fileName(port, imodem));

    if (file.open(QIODevice::ReadOnly)) {
        const QByteArray image = file.readAll();
        if (image.size() == size)
            return image;
    }
    return factorySettings(size);
}

bool
CourierSettings::save(int port, const QByteArray &image)
{
    QSaveFile file(fileName(port, image.size() == COURIER_IMODEM_SETTINGS_SIZE));

    return file.open(QIODevice::WriteOnly) && (file.write(image) == image.size()) && file.commit();
}

QByteArray
CourierSettings::loadFirmware(int port, const char *file, bool imodem)
{
    QByteArray rom(imodem ? COURIER_IMODEM_ROM_SIZE : COURIER_ROM_SIZE, 0);
    char       name[32];

    COURIER_NVR_NAME(name, port, imodem);
    rom.resize((file != nullptr) ? static_cast<int>(courier_board_firmware(file, name, bytes(rom), rom.size())) : 0);
    return rom;
}

int
CourierSettings::get(const char *name) const
{
    return courier_settings_get(bytes(settings), settings.size(), name);
}

void
CourierSettings::set(const char *name, int value)
{
    if (showing)
        return;
    courier_settings_set(bytes(settings), settings.size(), name, value);
    /* The same register can be on more than one page. */
    showSettings();
}

void
CourierSettings::showSettings()
{
    showing = true;
    for (const auto &field : fields)
        field();
    showing = false;
}

void
CourierSettings::addChoice(QFormLayout *form, const QString &label, const char *name, const Choices &choices, int mask)
{
    auto *box = new QComboBox;

    box->setObjectName(name);
    for (const auto &choice : choices)
        box->addItem(choice.first, choice.second);
    form->addRow(label + Preferences::labelColon(), box);
    connect(box, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, box, name, mask](int index) {
        if (index >= 0)
            set(name, (get(name) & ~mask) | box->itemData(index).toInt());
    });
    fields.append([this, box, name, mask] { box->setCurrentIndex(box->findData(get(name) & mask)); });
}

void
CourierSettings::addNumber(QFormLayout *form, const QString &label, const char *name, const QString &suffix, double scale)
{
    auto *box = new QDoubleSpinBox;

    box->setObjectName(name);
    box->setDecimals((scale < 0.1) ? 2 : ((scale < 1) ? 1 : 0));
    box->setSingleStep(scale);
    box->setRange(0, 255 * scale);
    if (!suffix.isEmpty())
        box->setSuffix(QStringLiteral(" ") + suffix);
    form->addRow(label + Preferences::labelColon(), box);
    connect(box, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this, name, scale](double value) { set(name, qRound(value / scale)); });
    fields.append([this, box, name, scale] { box->setValue(get(name) * scale); });
}

void
CourierSettings::addFlag(QFormLayout *form, const QString &text, const char *name, int mask, bool inverted)
{
    auto *box = new QCheckBox(text);

    box->setObjectName(QStringLiteral("%1_%2").arg(name).arg(mask));
    form->addRow(box);
    connect(box, &QCheckBox::toggled, this, [this, name, mask, inverted](bool on) {
        set(name, (on != inverted) ? (get(name) | mask) : (get(name) & ~mask));
    });
    fields.append([this, box, name, mask, inverted] { box->setChecked(!!(get(name) & mask) != inverted); });
}

QWidget *
CourierSettings::callsPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);

    addChoice(form, tr("Dialing"), "P", { { tr("Tone"), 0 }, { tr("Pulse"), 1 } });
    addChoice(form, tr("Pulse ratio"), "&P", { { tr("North America"), 0 }, { tr("United Kingdom"), 1 } });
    addChoice(form, tr("Result codes"), "X",
              { { tr("Basic"), 0 }, { tr("Extended"), 1 }, { tr("Advanced (%1)").arg(2), 2 }, { tr("Advanced (%1)").arg(3), 3 },
                { tr("Advanced (%1)").arg(4), 4 }, { tr("Advanced (%1)").arg(5), 5 }, { tr("Advanced (%1)").arg(6), 6 },
                { tr("Advanced (%1)").arg(7), 7 } });
    addNumber(form, tr("Answer after rings (0 for never)"), "S0", QString());
    addNumber(form, tr("Wait for dial tone"), "S6", tr("s"));
    addNumber(form, tr("Wait for the other modem"), "S7", tr("s"));
    addNumber(form, tr("Pause for a comma"), "S8", tr("s"));
    addNumber(form, tr("Length of tones and gaps"), "S11", tr("ms"));
    addNumber(form, tr("Hang up when idle (0 for never)"), "S19", tr("min"));
    addChoice(form, tr("Speaker"), "M",
              { { tr("Off"), 0 }, { tr("On until connected"), 1 }, { tr("Always on"), 2 }, { tr("On after dialing until connected"), 3 } });
    addChoice(form, tr("Speaker volume"), "L", { { tr("Lowest"), 0 }, { tr("Low"), 1 }, { tr("Medium"), 2 }, { tr("High"), 3 } });

    return page;
}

QWidget *
CourierSettings::connectionPage()
{
    static const int speeds[] = { 0, 300, 1200, 2400, 4800, 7200, 9600, 12000, 14400, 16800, 19200, 21600, 24000, 26400,
                                  28800, 31200, 33600, 28000, 29333, 30666, 32000, 33333, 34666, 36000, 37333, 38666,
                                  40000, 41333, 42666, 44000, 45333, 46666, 48000, 49333, 50666, 52000, 53333, 54666,
                                  56000, 57333 };
    auto            *page     = new QWidget;
    auto            *form     = new QFormLayout(page);
    Choices          fixed    = { { tr("Highest possible"), 0 } };
    Choices          lowest   = { { tr("No limit"), 0 } };

    /* The codes are not in order of speed. */
    QList<QPair<int, int>> sorted;
    for (int code = 1; code < int(sizeof(speeds) / sizeof(speeds[0])); code++)
        sorted.append({ speeds[code], code });
    std::sort(sorted.begin(), sorted.end());
    for (const auto &speed : sorted) {
        fixed.append({ tr("%1 bps").arg(speed.first), speed.second });
        lowest.append({ tr("%1 bps").arg(speed.first), speed.second });
    }

    addChoice(form, tr("Error control"), "&M", { { tr("Off"), 0 }, { tr("If possible"), 4 }, { tr("Required"), 5 } });
    addChoice(form, tr("Error control protocol"), "S27",
              { { tr("V.42, then MNP"), 0 }, { tr("V.42"), 16 }, { tr("MNP"), 32 }, { tr("V.42 without detection"), 48 } }, 48);
    addChoice(form, tr("Data compression"), "&K", { { tr("Off"), 0 }, { tr("Automatic"), 1 }, { tr("On"), 2 }, { tr("V.42bis only"), 3 } });
    addChoice(form, tr("Connection speed"), "&N", fixed);
    addChoice(form, tr("Lowest speed"), "&U", lowest);
    addChoice(form, tr("Call with"), "B", { { tr("ITU standards"), 0 }, { tr("HST"), 1 } });
    addFlag(form, tr("V.90"), "S58", 32, true);
    addFlag(form, tr("x2"), "S58", 1, true);
    addFlag(form, tr("V.34"), "S56", 64, true);
    addFlag(form, tr("V.34 above 28800 bps"), "S56", 32, true);
    addFlag(form, tr("V.FC"), "S56", 128, true);
    addFlag(form, tr("V.32terbo"), "S34", 128, true);
    addChoice(form, tr("Guard tone"), "&G", { { tr("None"), 0 }, { tr("550 Hz"), 1 }, { tr("1800 Hz"), 2 } });
    addFlag(form, tr("Leased line"), "&L", 1);

    return page;
}

void
CourierSettings::addCountry(QFormLayout *form)
{
    char    name[COURIER_COUNTRY_LENGTH + 1];
    Choices choices;

    while (!courier_rom_country(bytes(std::as_const(rom)), rom.size(), static_cast<int>(choices.size()), name))
        choices.append({ QString::fromLatin1(name), static_cast<int>(choices.size()) });
    /* The first versions are for one country only. */
    if (choices.size() < 2)
        return;
    std::sort(choices.begin() + 1, choices.end());

    auto *box = new QComboBox;
    box->setObjectName("COUNTRY");
    for (const auto &choice : choices)
        box->addItem(choice.first, choice.second);
    form->addRow(tr("Country") + Preferences::labelColon(), box);
    connect(box, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, box](int index) {
        if (showing || (index < 0))
            return;
        courier_settings_set_country(bytes(settings), settings.size(), bytes(std::as_const(rom)), rom.size(), box->itemData(index).toInt());
        showSettings();
    });
    fields.append([this, box] { box->setCurrentIndex(box->findData(get("COUNTRY"))); });

    if (settings.size() == COURIER_IMODEM_SETTINGS_SIZE)
        return;
    auto *about = new QLabel(tr("The telephone line sounds and rings as in this country too. S registers for dialling change with it, and AT&F1 loads the rest of its settings."));
    about->setTextFormat(Qt::PlainText);
    about->setWordWrap(true);
    form->addRow(about);
}

QWidget *
CourierSettings::isdnPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);

    addChoice(form, tr("Line type"), "*W", { { "AT&T 5ESS", 0 }, { "Northern Telecom DMS-100", 1 }, { "US National ISDN-1", 2 }, { "US National ISDN-2", 3 }, { "ETSI NET3", 4 }, { tr("Germany 1TR6"), 5 }, { tr("France VNx"), 6 } });
    addCountry(form);

    auto *about = new QLabel(tr("On a European line, ETSI NET3, 1TR6 or VNx, the modem only makes calls if its country is not US/Canada, and rings for calls from modems only after ATS67=8, as they go to its telephone socket. On a National ISDN-2 line it only makes calls after AT*S1= with any number, and on a 5ESS after AT*S1=, AT*S2=, AT*P1= and AT*P2=, then AT&W and a hard reset. The rest is set by commands."));
    about->setTextFormat(Qt::PlainText);
    about->setWordWrap(true);
    form->addRow(about);

    return page;
}

QWidget *
CourierSettings::featuresPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);

    auto *about = new QLabel(tr("What the modem was sold with. The commands on the other pages can only choose among these."));
    about->setWordWrap(true);
    form->addRow(about);
    addFlag(form, tr("Fax"), "FEATURES", COURIER_FEATURE_FAX);
    addFlag(form, tr("V.32terbo"), "FEATURES", COURIER_FEATURE_TERBO);
    addFlag(form, tr("x2 and V.90"), "FEATURES", COURIER_FEATURE_V90);
    auto *always = new QLabel(tr("Firmware from April 1998 on always has x2 and V.90."));
    always->setWordWrap(true);
    form->addRow(always);

    addCountry(form);

    return page;
}

QWidget *
CourierSettings::serialPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);

    addChoice(form, tr("Port speed"), "&B",
              { { tr("Follows the connection"), 0 }, { tr("Fixed"), 1 }, { tr("Fixed with error control"), 2 } });
    addChoice(form, tr("Flow control to the modem"), "&H",
              { { tr("Off"), 0 }, { tr("CTS"), 1 }, { tr("Xon/Xoff"), 2 }, { tr("CTS and Xon/Xoff"), 3 } });
    addChoice(form, tr("Flow control to the computer"), "&R",
              { { tr("CTS follows RTS"), 0 }, { tr("Ignore RTS"), 1 }, { tr("RTS"), 2 } });
    addChoice(form, tr("Xon/Xoff from the computer"), "&I",
              { { tr("Off"), 0 }, { tr("Xon/Xoff"), 1 }, { tr("Xon/Xoff, not passed on"), 2 }, { tr("HP Enq/Ack, host"), 3 },
                { tr("HP Enq/Ack, terminal"), 4 }, { tr("Xon/Xoff without error control"), 5 } });
    addChoice(form, tr("Data set ready"), "&S",
              { { tr("Always on"), 0 }, { tr("On in a call"), 1 }, { tr("Pulse, CTS follows carrier"), 2 }, { tr("Pulse"), 3 },
                { tr("Follows carrier"), 4 }, { tr("On in a call, CTS follows carrier"), 5 } });
    addChoice(form, tr("Connection result codes"), "&A",
              { { tr("Speed"), 0 }, { tr("Speed and ARQ"), 1 }, { tr("Speed, ARQ and modulation"), 2 }, { tr("All"), 3 } });
    addChoice(form, tr("Break"), "&Y",
              { { tr("Clears data, not sent"), 0 }, { tr("Clears data, sent at once"), 1 }, { tr("Sent at once"), 2 },
                { tr("Sent in turn"), 3 } });
    addNumber(form, tr("Notice loss of DTR after"), "S25", tr("s"), 0.01);
    addFlag(form, tr("Reset when DTR is lost"), "S13", 1);
    addFlag(form, tr("Show typed characters in a call"), "F", 1, true);

    return page;
}

QWidget *
CourierSettings::phonesPage()
{
    static const QRegularExpression dialable(QStringLiteral("[0-9*#,;!@()/PRTWprtw-]*"));
    auto                           *page = new QWidget;
    auto                           *form = new QFormLayout(page);

    auto *about = new QLabel(tr("ATDS0 to ATDS5 dial these. A comma pauses, and W waits for a second dial tone."));
    about->setWordWrap(true);
    form->addRow(about);
    for (int slot = 0; slot < COURIER_PHONES; slot++) {
        auto *edit = new QLineEdit;
        edit->setObjectName(QStringLiteral("phone%1").arg(slot));
        edit->setMaxLength(COURIER_PHONE_LENGTH);
        edit->setValidator(new QRegularExpressionValidator(dialable, edit));
        form->addRow(tr("Number %1").arg(slot) + Preferences::labelColon(), edit);
        connect(edit, &QLineEdit::textEdited, this, [this, slot](const QString &text) {
            courier_settings_set_phone(bytes(settings), settings.size(), slot, text.toUpper().toLatin1().constData());
        });
        fields.append([this, edit, slot] {
            char number[COURIER_PHONE_LENGTH + 1];
            courier_settings_get_phone(bytes(settings), settings.size(), slot, number);
            edit->setText(QString::fromLatin1(number));
        });
    }

    return page;
}

QWidget *
CourierSettings::registersPage()
{
    const QList<QPair<int, QString>> names = {
        { 0, tr("Rings before answering") },
        { 2, tr("Escape character") },
        { 3, tr("Carriage return character") },
        { 4, tr("Line feed character") },
        { 5, tr("Backspace character") },
        { 6, tr("Wait for dial tone, s") },
        { 7, tr("Wait for carrier, s") },
        { 8, tr("Pause for a comma, s") },
        { 9, tr("Carrier detect time, 1/10 s") },
        { 10, tr("Carrier loss time, 1/10 s") },
        { 11, tr("Length of tones and gaps, ms") },
        { 12, tr("Escape guard time, 1/50 s") },
        { 13, tr("Bits: reset and originate options") },
        { 14, tr("Bits: hang up on escape") },
        { 15, tr("Bits: MNP and fallback options") },
        { 19, tr("Inactivity timeout, min") },
        { 21, tr("Break length, 1/100 s") },
        { 22, tr("Xon character") },
        { 23, tr("Xoff character") },
        { 24, tr("DSR pulse time, 1/50 s") },
        { 25, tr("DTR recognition time, 1/100 s") },
        { 26, tr("RTS to CTS delay, 1/100 s") },
        { 27, tr("Bits: V.21, V.32, V.42 and MNP options") },
        { 28, tr("V.32 handshake time, 1/10 s") },
        { 29, tr("V.21 handshake time, 1/10 s") },
        { 34, tr("Bits: V.32bis, V.23 and V.32terbo options") },
        { 44, tr("Leased line delay, s") },
        { 51, tr("Bits: no error control at low speeds") },
        { 53, tr("Bits: dial security") },
        { 54, tr("Bits: symbol rates and V.8 disabled") },
        { 55, tr("Bits: trellis codes disabled") },
        { 56, tr("Bits: V.34 options and V.FC disabled") },
        { 58, tr("Bits: x2 and V.90 disabled") },
        { 69, tr("Bits: serial Plug and Play disabled") }
    };
    auto *page   = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *table  = new QTableWidget(0, 3);

    table->setObjectName(QStringLiteral("registers"));
    table->setHorizontalHeaderLabels({ tr("Register"), tr("Value"), tr("Meaning") });
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);
    for (int number = 0; number < 70; number++) {
        const QString name = QStringLiteral("S%1").arg(number);
        if (get(name.toLatin1().constData()) < 0)
            continue;
        QString meaning = tr("Reserved");
        for (const auto &known : names)
            if (known.first == number)
                meaning = known.second;

        const int row = table->rowCount();
        table->insertRow(row);
        for (int column = 0; column < 3; column++) {
            auto *item = new QTableWidgetItem((column == 0) ? name : ((column == 2) ? meaning : QString()));
            if (column != 1)
                item->setFlags(item->flags() & ~Qt::ItemIsEditable);
            table->setItem(row, column, item);
        }
    }
    layout->addWidget(table);

    connect(table, &QTableWidget::cellChanged, this, [this, table](int row, int column) {
        if (showing || (column != 1))
            return;
        bool      number = false;
        const int value  = table->item(row, 1)->text().toInt(&number);
        const auto name  = table->item(row, 0)->text().toLatin1();
        /* What is not a number up to 255 changes back. */
        set(name.constData(), (number && (value >= 0) && (value <= 255)) ? value : get(name.constData()));
    });
    fields.append([this, table] {
        for (int row = 0; row < table->rowCount(); row++)
            table->item(row, 1)->setText(QString::number(get(table->item(row, 0)->text().toLatin1().constData())));
    });

    return page;
}

void
CourierSettings::importFile()
{
    const QString name = QFileDialog::getOpenFileName(this, tr("Import modem settings"), QString(),
                                                      tr("EEPROM images") % util::DlgFilter({ "bin", "nvr" }) %
                                                          tr("All files") % util::DlgFilter({ "*" }, true));
    if (name.isEmpty())
        return;

    QFile            file(name);
    const QByteArray image = file.open(QIODevice::ReadOnly) ? file.read(settings.size() + 1) : QByteArray();
    if ((image.size() != settings.size()) || !courier_settings_valid(bytes(image), image.size())) {
        QMessageBox::critical(this, tr("Import modem settings"), tr("This is not a copy of a Courier modem's settings."));
        return;
    }
    settings = image;
    showSettings();
}

void
CourierSettings::exportFile()
{
    const QString name = QFileDialog::getSaveFileName(this, tr("Export modem settings"), QStringLiteral("courier.bin"),
                                                      tr("EEPROM images") % util::DlgFilter({ "bin", "nvr" }, true));
    if (name.isEmpty())
        return;

    QFile file(name);
    if (!file.open(QIODevice::WriteOnly) || (file.write(settings) != settings.size()))
        QMessageBox::critical(this, tr("Export modem settings"), tr("The file could not be written."));
}

CourierSettings::CourierSettings(const QByteArray &image, const QByteArray &rom, QWidget *parent)
    : QDialog(parent)
    , settings(image)
    , rom(rom)
{
    setWindowTitle(tr("Modem settings"));

    auto *layout = new QVBoxLayout(this);
    /* The firmware ignores a store it finds damaged. */
    if (!courier_settings_valid(bytes(settings), settings.size()))
        settings = factorySettings(settings.size());

    auto *tabs = new QTabWidget;
    tabs->setUsesScrollButtons(false); /* The window is as wide as they are. */
    if (settings.size() == COURIER_IMODEM_SETTINGS_SIZE) {
        tabs->addTab(isdnPage(), tr("ISDN line"));
    } else {
        tabs->addTab(callsPage(), tr("Calls"));
        tabs->addTab(connectionPage(), tr("Connection"));
        tabs->addTab(featuresPage(), tr("Features"));
        tabs->addTab(serialPage(), tr("Computer"));
        tabs->addTab(phonesPage(), tr("Numbers"));
        tabs->addTab(registersPage(), tr("Registers"));
    }
    layout->addWidget(tabs);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
    connect(buttons->addButton(tr("Import…"), QDialogButtonBox::ActionRole), &QPushButton::clicked, this, &CourierSettings::importFile);
    connect(buttons->addButton(tr("Export…"), QDialogButtonBox::ActionRole), &QPushButton::clicked, this, &CourierSettings::exportFile);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, [this] {
        settings = factorySettings(settings.size());
        showSettings();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    showSettings();
}
