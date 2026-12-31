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
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#ifndef QT_COURIERSETTINGS_HPP
#define QT_COURIERSETTINGS_HPP

#include <QByteArray>
#include <QDialog>
#include <QList>
#include <QPair>

#include <functional>

class QFormLayout;

class CourierSettings : public QDialog {
    Q_OBJECT

public:
    /* The contents of the modem's settings EEPROM, and of the file with its firmware,
       which has the countries that it can be set for. */
    CourierSettings(const QByteArray &image, const QByteArray &rom, QWidget *parent = nullptr);

    QByteArray image() const { return settings; }

    /* The EEPROM of the modem on a COM port, counting from 1, or of the
       internal one for 0, or what the I-modem has instead. A modem never used
       has the factory settings. */
    static QByteArray load(int port, bool imodem);
    static bool       save(int port, const QByteArray &image);
    /* Its firmware, from that file, or as the modem has updated it. */
    static QByteArray loadFirmware(int port, const char *file, bool imodem);

private:
    using Choices = QList<QPair<QString, int>>;

    QByteArray                   settings;
    QByteArray                   rom;
    QList<std::function<void()>> fields; /* each shows its setting again */
    bool                         showing = false;

    int  get(const char *name) const;
    void set(const char *name, int value);
    void showSettings();

    void addChoice(QFormLayout *form, const QString &label, const char *name, const Choices &choices, int mask = 0xff);
    void addNumber(QFormLayout *form, const QString &label, const char *name, const QString &suffix, double scale = 1);
    void addFlag(QFormLayout *form, const QString &text, const char *name, int mask, bool inverted = false);

    void addCountry(QFormLayout *form);

    QWidget *isdnPage(); /* the only one for the I-modem */
    QWidget *callsPage();
    QWidget *connectionPage();
    QWidget *featuresPage();
    QWidget *serialPage();
    QWidget *phonesPage();
    QWidget *registersPage();

    void importFile();
    void exportFile();
};

#endif // QT_COURIERSETTINGS_HPP
