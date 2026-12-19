/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QT_PREFERENCESVIDEOINPUT_HPP
#define QT_PREFERENCESVIDEOINPUT_HPP

#include <QWidget>

class FileField;
class QLineEdit;

class PreferencesVideoInput : public QWidget {
    Q_OBJECT

public:
    explicit PreferencesVideoInput(QWidget *parent = nullptr);
    void save();

private:
    FileField *ffmpegOverride;
    QLineEdit *resolvedExecutable;
};

#endif
