/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Header for 86Box VM manager add machine wizard
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#ifndef QT_VMMANAGER_ADDMACHINE_H
#define QT_VMMANAGER_ADDMACHINE_H

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QWizard>

// Implementation note: There are several classes in this header:
// One for the main Wizard class and one for each page of the wizard

class VMManagerAddMachine final : public QWizard {
    Q_OBJECT

public:
    enum {
        Page_Source,
        Page_NameAndLocation,
        Page_Conclusion,
        Page_Hardware,
        Page_Storage,
        Page_Review
    };

    explicit VMManagerAddMachine(QWidget *parent = nullptr);

private:
    void addClassicPages();
};

class VMManagerImportMachine final : public QWizard {
    Q_OBJECT

public:
    explicit VMManagerImportMachine(QWidget *parent = nullptr);
    QString configPath() const;
};

void configureMachineWizard(QWizard &wizard);

class NameAndLocationPage final : public QWizardPage {
    Q_OBJECT

public:
    explicit NameAndLocationPage(QWidget *parent = nullptr);
    [[nodiscard]] int nextId() const override;

private:
    QLineEdit *systemName;
#ifdef CUSTOM_SYSTEM_LOCATION
    QLineEdit *systemLocation;
#endif
    QLineEdit *displayName;
    QCheckBox *skipWizard;
    QLabel    *systemNameValidation;
    QRegularExpression dirValidate;
#ifdef CUSTOM_SYSTEM_LOCATION
    QLabel            *systemLocationValidation;
private slots:
    void chooseDirectoryLocation();
#endif
protected:
    void               initializePage() override;
    [[nodiscard]] bool isComplete() const override;
    bool               eventFilter(QObject *watched, QEvent *event) override;
};

class ConclusionPage final : public QWizardPage {
    Q_OBJECT
public:
    explicit ConclusionPage(QWidget *parent = nullptr);
    int nextId() const override { return -1; }

private:
    QLabel *topLabel;
    QLabel *systemName;
#ifdef CUSTOM_SYSTEM_LOCATION
    QLabel *systemLocation;
#endif
    QLabel *displayNameLabel;
    QLabel *displayName;

protected:
    void initializePage() override;
};

#endif // QT_VMMANAGER_ADDMACHINE_H
