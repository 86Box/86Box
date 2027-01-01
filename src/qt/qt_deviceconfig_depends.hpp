/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Device options that depend on the choice in another one.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis
 */
#ifndef QT_DEVICECONFIG_DEPENDS_HPP
#define QT_DEVICECONFIG_DEPENDS_HPP

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QPair>
#include <QString>

#include <functional>

class QFormLayout;
class QWidget;
struct _device_config_;

/* The options of a dialog with depends_on in their device_config_t, which has the
   rules. The dialog adds all of its options, in their order, and then calls start(). */
class DeviceConfigDepends : public QObject {
public:
    explicit DeviceConfigDepends(QObject *parent) : QObject(parent) { }

    /* The option or group in the last row of the layout, and its stored setting. */
    void add(const _device_config_ *config, QFormLayout *layout, const QString &setting = QString());
    /* One that the dialog does not have, as a list of ROMs if none has its files. */
    void addMissing(const _device_config_ *config);
    void start();
    /* Before the settings are saved: a file name can still be new if its field has the focus. */
    void finish();

    /* What the dialog does after options were shown or left out. */
    std::function<void()> changed;

    /* Whether the option, or its group, is not shown. Its setting is to stay as it is. */
    bool isLeftOut(const _device_config_ *config) const;

private:
    struct Option {
        const _device_config_     *config;
        QFormLayout               *layout;
        QWidget                   *field;    /* None if it is missing. */
        QString                    setting;  /* The ROM or file that is wanted. */
        int                        selector; /* The option that this depends on, or -1. */
        bool                       used;
        QList<QPair<QString, int>> roms;     /* All of them. */
    };
    QList<Option> options;
    bool          updating = false;

    int        choiceFor(const Option &option) const;
    QByteArray valueOf(const Option &option, int row) const;
    bool       applies(const Option &option, int row) const;
    bool       fits(const Option &option, int row, const char *choice) const;
    bool       isLeftOut(const Option &option) const;
    void       show(Option &option);
    void       listRoms(const Option &option);
    void       checkFile(const Option &option);
    void       selectFor(const Option &option);
    void       update(int selector);
};

#endif // QT_DEVICECONFIG_DEPENDS_HPP
