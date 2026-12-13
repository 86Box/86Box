/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          86Box VM manager system details section module
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#ifndef QT_VMMANAGER_DETAILSECTION_H
#define QT_VMMANAGER_DETAILSECTION_H

#include <QLabel>
#include <QGridLayout>
#include <QApplication>
#include "qt_vmmanager_system.hpp"

QT_BEGIN_NAMESPACE
namespace Ui {
class DetailSection;
}
QT_END_NAMESPACE

class VMManagerDetailSection final : public QWidget {
    Q_OBJECT

public:
    explicit VMManagerDetailSection(const QString &sectionName);
    ~VMManagerDetailSection() override;

    void addSection(const QString &name, const QString &value, VMManager::Display::Name displayField = VMManager::Display::Name::Unknown);
    void setSections();
    void clear();

    static const QString sectionSeparator;

signals:
    void propertyActivated(VMManager::Display::Name field, int row);

#ifdef Q_OS_WINDOWS
public slots:
    void updateStyle();
#endif

private:
    QGridLayout *frameGridLayout;

    struct DetailSection {
        QString name;
        QString value;
        VMManager::Display::Name field;
    };

    QVector<DetailSection> sections;
    Ui::DetailSection     *ui;
};

#endif // QT_VMMANAGER_DETAILSECTION_H
