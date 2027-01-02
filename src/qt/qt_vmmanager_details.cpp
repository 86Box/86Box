/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          86Box VM manager system details module
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include <QApplication>
#include <QDebug>
#include <QBuffer>
#include <QImageReader>
#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>
#include <QTableView>
#include <QStyle>

extern "C" {
#include <86box/86box.h>
}

#include "qt_preferences.hpp"
#include "qt_util.hpp"
#include "qt_vmmanager_details.hpp"
#include "qt_vmmanager_main.hpp"
#include "qt_vmmanager_model.hpp"
#include "ui_qt_vmmanager_details.h"

#define TOOLBUTTON_STYLESHEET "QToolButton {background: transparent; border: none; padding: 5px} QToolButton:hover {background: palette(midlight)} QToolButton:pressed {background: palette(mid)}"

using namespace VMManager;

VMManagerDetails::VMManagerDetails(QWidget *parent, QObject *vmm)
    : QWidget(parent)
    , ui(new Ui::VMManagerDetails)
{
    ui->setupUi(this);

    const auto leftColumnLayout = qobject_cast<QVBoxLayout *>(ui->leftColumn->layout());

    // Each section here gets its own VMManagerDetailSection, named in the constructor.
    // When a system is selected in the list view it is updated through this object
    // See updateData() for the implementation

    systemSection = new VMManagerDetailSection(tr("System", "Header for System section in VM Manager Details"));
    ui->leftColumn->layout()->addWidget(systemSection);
    // These horizontal lines are used for the alternate layout which may possibly
    // be a preference one day.
    // ui->leftColumn->layout()->addWidget(createHorizontalLine());

    videoSection = new VMManagerDetailSection(tr("Display", "Header for Display section in VM Manager Details"));
    ui->leftColumn->layout()->addWidget(videoSection);
    // ui->leftColumn->layout()->addWidget(createHorizontalLine());

    storageSection = new VMManagerDetailSection(tr("Storage", "Header for Storage section in VM Manager Details"));
    ui->leftColumn->layout()->addWidget(storageSection);
    // ui->leftColumn->layout()->addWidget(createHorizontalLine());

    audioSection = new VMManagerDetailSection(tr("Audio", "Header for Audio section in VM Manager Details"));
    ui->leftColumn->layout()->addWidget(audioSection);
    // ui->leftColumn->layout()->addWidget(createHorizontalLine());

    networkSection = new VMManagerDetailSection(tr("Network", "Header for Network section in VM Manager Details"));
    ui->leftColumn->layout()->addWidget(networkSection);
    // ui->leftColumn->layout()->addWidget(createHorizontalLine());

    inputSection = new VMManagerDetailSection(tr("Input devices", "Header for Input section in VM Manager Details"));
    ui->leftColumn->layout()->addWidget(inputSection);
    // ui->leftColumn->layout()->addWidget(createHorizontalLine());

    portsSection = new VMManagerDetailSection(tr("Ports", "Header for Input section in VM Manager Details"));
    ui->leftColumn->layout()->addWidget(portsSection);

    otherSection = new VMManagerDetailSection(tr("Other devices", "Header for Other devices section in VM Manager Details"));
    ui->leftColumn->layout()->addWidget(otherSection);

    // This is like adding a spacer
    leftColumnLayout->addStretch();

    // Event filter for the notes to save when it loses focus
    ui->notesTextEdit->installEventFilter(this);

    // Default screenshot label and thumbnail (image inside the label) sizes
    screenshotThumbnailSize = QSize(240, 160);

    // Set the icons for the screenshot navigation buttons
    ui->screenshotNext->setIcon(QApplication::style()->standardIcon(QStyle::SP_ArrowRight));
    ui->screenshotPrevious->setIcon(QApplication::style()->standardIcon(QStyle::SP_ArrowLeft));
    // Disabled by default
    ui->screenshotNext->setEnabled(false);
    ui->screenshotPrevious->setEnabled(false);
    // Connect their signals
    connect(ui->screenshotNext, &QToolButton::clicked, this, &VMManagerDetails::nextScreenshot);
    connect(ui->screenshotPrevious, &QToolButton::clicked, this, &VMManagerDetails::previousScreenshot);
    ui->ssNavTBHolder->setStyleSheet(TOOLBUTTON_STYLESHEET);

    // Margins are a little different on macos
#ifdef Q_OS_MACOS
    ui->systemLabel->setMargin(15);
#else
    ui->systemLabel->setMargin(10);
#endif

    pauseIcon = QIcon(":/menuicons/qt/icons/pause.ico");
    runIcon   = QIcon(":/menuicons/qt/icons/run.ico");

    ui->welcomeScreenImage->setPixmap(QIcon(":/settings/qt/icons/86Box-gray.ico").pixmap(QSize(128, 128)));
    if (auto *main = qobject_cast<VMManagerMain *>(vmm))
        connect(ui->welcomeScreenText, &QLabel::linkActivated, main, &VMManagerMain::newMachineWizard);

    // Experimenting
    startPauseButton = new QToolButton();
    startPauseButton->setIcon(runIcon);
    startPauseButton->setAutoRaise(true);
    startPauseButton->setEnabled(false);
    startPauseButton->setToolTip(tr("Start"));
    ui->toolButtonHolder->setStyleSheet(TOOLBUTTON_STYLESHEET);
    resetButton = new QToolButton();
    resetButton->setIcon(QIcon(":/menuicons/qt/icons/hard_reset.ico"));
    resetButton->setEnabled(false);
    resetButton->setToolTip(tr("Hard reset"));
    stopButton = new QToolButton();
    stopButton->setIcon(QIcon(":/menuicons/qt/icons/acpi_shutdown.ico"));
    stopButton->setEnabled(false);
    stopButton->setToolTip(tr("Force shutdown"));
    configureButton = new QToolButton();
    configureButton->setIcon(QIcon(":/menuicons/qt/icons/settings.ico"));
    configureButton->setEnabled(false);
    configureButton->setToolTip(tr("Settings…"));
    cadButton = new QToolButton();
    cadButton->setIcon(QIcon(":menuicons/qt/icons/send_cad.ico"));
    cadButton->setEnabled(false);
    cadButton->setToolTip(tr("Ctrl+Alt+Del"));

    ui->toolButtonHolder->layout()->addWidget(startPauseButton);
    ui->toolButtonHolder->layout()->addWidget(resetButton);
    ui->toolButtonHolder->layout()->addWidget(stopButton);
    ui->toolButtonHolder->layout()->addWidget(cadButton);
    ui->toolButtonHolder->layout()->addWidget(configureButton);

    ui->notesTextEdit->setEnabled(false);

    ui->welcomeScreen->setVisible(true);
    ui->systemLabel->setVisible(false);
    ui->LeftRight->setVisible(false);

#ifdef Q_OS_WINDOWS
    connect(this, &VMManagerDetails::styleUpdated, systemSection, &VMManagerDetailSection::updateStyle);
    connect(this, &VMManagerDetails::styleUpdated, videoSection, &VMManagerDetailSection::updateStyle);
    connect(this, &VMManagerDetails::styleUpdated, storageSection, &VMManagerDetailSection::updateStyle);
    connect(this, &VMManagerDetails::styleUpdated, audioSection, &VMManagerDetailSection::updateStyle);
    connect(this, &VMManagerDetails::styleUpdated, networkSection, &VMManagerDetailSection::updateStyle);
    connect(this, &VMManagerDetails::styleUpdated, inputSection, &VMManagerDetailSection::updateStyle);
    connect(this, &VMManagerDetails::styleUpdated, portsSection, &VMManagerDetailSection::updateStyle);
    connect(this, &VMManagerDetails::styleUpdated, otherSection, &VMManagerDetailSection::updateStyle);

    QApplication::setFont(Preferences::getUIFont());
#endif

    for (auto *section : {systemSection, videoSection, storageSection, audioSection, networkSection,
                          inputSection, portsSection, otherSection}) {
        connect(section, &VMManagerDetailSection::propertyActivated, this, [this](Display::Name field, int row) {
            if (sysconfig)
                sysconfig->openProperty(field, row);
        });
    }
    previewInterval = VMManagerConfig(VMManagerConfig::ConfigType::General).settings->value("preview_ms", 1000).toInt();
    ui->screenshot->installEventFilter(this);
    window()->installEventFilter(this);
    connect(&previewTimer, &QTimer::timeout, this, [this] {
        if (sysconfig && isVisible() && !window()->isMinimized() && ui->screenshot->isVisible())
            sysconfig->requestPreview();
        else
            previewTimer.stop();
    });
    reset();
}

VMManagerDetails::~VMManagerDetails()
{
    delete ui;
}

void
VMManagerDetails::reset()
{
    detachMachine();
    systemSection->clear();
    videoSection->clear();
    storageSection->clear();
    audioSection->clear();
    networkSection->clear();
    inputSection->clear();
    portsSection->clear();
    otherSection->clear();
    systemSection->setSections();
    videoSection->setSections();
    storageSection->setSections();
    audioSection->setSections();
    networkSection->setSections();
    inputSection->setSections();
    portsSection->setSections();
    otherSection->setSections();

    ui->screenshotNext->setEnabled(false);
    ui->screenshotPrevious->setEnabled(false);
    ui->screenshot->setPixmap(QString());
    ui->screenshot->setFixedSize(240, 160);
    ui->screenshot->setFrameStyle(QFrame::Box | QFrame::Sunken);
    ui->screenshot->setText(tr("No screenshot"));
    ui->screenshot->setEnabled(false);
    ui->screenshot->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);

    startPauseButton->setEnabled(false);
    resetButton->setEnabled(false);
    stopButton->setEnabled(false);
    configureButton->setEnabled(false);
    cadButton->setEnabled(false);

    ui->welcomeScreen->setVisible(true);
    ui->systemLabel->setVisible(false);
    ui->LeftRight->setVisible(false);

    ui->systemLabel->setText(tr("No Machines Found!"));
    ui->systemLabel->setStyleSheet("");
    ui->statusLabel->setText("");
    ui->scrollArea->setStyleSheet("");

    ui->notesTextEdit->setPlainText("");
    ui->notesTextEdit->setEnabled(false);

    screenshots.clear();
}

void
VMManagerDetails::updateData(VMManagerSystem *passed_sysconfig)
{

    // Set the scrollarea background but also set the scroll bar to none. Otherwise it will also
    // set the scrollbar background to the same.
    ui->scrollArea->setStyleSheet("");
    ui->systemLabel->setStyleSheet("");

    detachMachine();
    sysconfig = passed_sysconfig;
    connect(sysconfig, &VMManagerSystem::previewChanged, this, &VMManagerDetails::showPreview);
    connect(resetButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::restartButtonPressed);
    connect(stopButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::shutdownForceButtonPressed);
    connect(configureButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::launchSettings);
    connect(cadButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::cadButtonPressed);
    cadButton->setEnabled(true);

    bool running = sysconfig->getProcessStatus() == VMManagerSystem::ProcessStatus::Running || sysconfig->getProcessStatus() == VMManagerSystem::ProcessStatus::RunningWaiting;
    if (running) {
        startPauseButton->setIcon(pauseIcon);
        connect(startPauseButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::pauseButtonPressed);
    } else {
        startPauseButton->setIcon(runIcon);
        connect(startPauseButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::startButtonPressed);
    }
    startPauseButton->setEnabled(true);
    configureButton->setEnabled(true);

    ui->welcomeScreen->setVisible(false);
    ui->systemLabel->setVisible(!machineTable);
    ui->LeftRight->setVisible(true);

    updateConfig(passed_sysconfig);
    updateScreenshots(passed_sysconfig);

    ui->systemLabel->setText(passed_sysconfig->displayName);
    ui->notesTextEdit->setPlainText(passed_sysconfig->notes);
    ui->notesTextEdit->setEnabled(true);

    disconnect(sysconfig->process, &QProcess::stateChanged, this, &VMManagerDetails::updateProcessStatus);
    connect(sysconfig->process, &QProcess::stateChanged, this, &VMManagerDetails::updateProcessStatus);

    disconnect(sysconfig, &VMManagerSystem::windowStatusChanged, this, &VMManagerDetails::updateWindowStatus);
    connect(sysconfig, &VMManagerSystem::windowStatusChanged, this, &VMManagerDetails::updateWindowStatus);

    disconnect(sysconfig, &VMManagerSystem::clientProcessStatusChanged, this, &VMManagerDetails::updateProcessStatus);
    connect(sysconfig, &VMManagerSystem::clientProcessStatusChanged, this, &VMManagerDetails::updateProcessStatus);

    connect(sysconfig, &VMManagerSystem::configurationChanged, this, &VMManagerDetails::onConfigUpdated);

    updateProcessStatus();
}

void
VMManagerDetails::onConfigUpdated(VMManagerSystem *passed_sysconfig)
{
    updateConfig(passed_sysconfig);
    updateScreenshots(passed_sysconfig);
    refreshPreview();
}

void
VMManagerDetails::setTableView(QTableView *table)
{
    machineTable = table;
    ui->systemLabel->setVisible(!table && sysconfig != nullptr);
    if (sysconfig) {
        updateSystemSection();
        updateProcessStatus();
    }
}

void
VMManagerDetails::updateSystemSection()
{
    // Keep a Settings link here for each specification hidden in the table.
    using Field = VMManager::Display::Name;
    systemSection->clear();
    const auto add = [this](int column, const QString &label, Field field) {
        if (!machineTable || machineTable->isColumnHidden(column))
            systemSection->addSection(label, sysconfig->getDisplayValue(field), field);
    };
    add(VMManagerModel::Board, "Machine", Field::Machine);
    add(VMManagerModel::Processor, "CPU", Field::CPU);
    add(VMManagerModel::RAM, "Memory", Field::Memory);
    systemSection->setSections();
}

void
VMManagerDetails::updateConfig(VMManagerSystem *passed_sysconfig)
{
    // Each detail section here has its own VMManagerDetailSection.
    // When a system is selected in the list view it is updated here, through this object:
    // * First you clear it with VMManagerDetailSection::clear()
    // * Then you add each line with VMManagerDetailSection::addSection()

    updateSystemSection();

    // Video
    videoSection->clear();
    videoSection->addSection("Video", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Video), VMManager::Display::Name::Video);
    videoSection->addSection("Video capture", passed_sysconfig->getDisplayValue(VMManager::Display::Name::VideoCapture), VMManager::Display::Name::VideoCapture);
    if (!passed_sysconfig->getDisplayValue(VMManager::Display::Name::Voodoo).isEmpty()) {
        videoSection->addSection("Voodoo", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Voodoo), VMManager::Display::Name::Voodoo);
    }

    // Disks
    storageSection->clear();
    storageSection->addSection("Disks", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Disks), VMManager::Display::Name::Disks);
    storageSection->addSection("Floppy", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Floppy), VMManager::Display::Name::Floppy);
    storageSection->addSection("CD-ROM", passed_sysconfig->getDisplayValue(VMManager::Display::Name::CD), VMManager::Display::Name::CD);
    storageSection->addSection("Removable disks", passed_sysconfig->getDisplayValue(VMManager::Display::Name::RDisk), VMManager::Display::Name::RDisk);
    storageSection->addSection("MO", passed_sysconfig->getDisplayValue(VMManager::Display::Name::MO), VMManager::Display::Name::MO);
    storageSection->addSection("Tape drives", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Tape), VMManager::Display::Name::Tape);
    storageSection->addSection("SCSI", passed_sysconfig->getDisplayValue(VMManager::Display::Name::SCSIController), VMManager::Display::Name::SCSIController);
    storageSection->addSection("Controllers", passed_sysconfig->getDisplayValue(VMManager::Display::Name::StorageController), VMManager::Display::Name::StorageController);
    storageSection->addSection("MD DATA", passed_sysconfig->getDisplayValue(VMManager::Display::Name::MD), VMManager::Display::Name::MD);

    // Audio
    audioSection->clear();
    audioSection->addSection("Audio", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Audio), VMManager::Display::Name::Audio);
    audioSection->addSection("MIDI Out", passed_sysconfig->getDisplayValue(VMManager::Display::Name::MidiOut), VMManager::Display::Name::MidiOut);

    // Network
    networkSection->clear();
    networkSection->addSection("NIC", passed_sysconfig->getDisplayValue(VMManager::Display::Name::NIC), VMManager::Display::Name::NIC);

    // Input
    inputSection->clear();
    inputSection->addSection("Keyboard", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Keyboard), VMManager::Display::Name::Keyboard);
    inputSection->addSection("Mouse", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Mouse), VMManager::Display::Name::Mouse);
    inputSection->addSection("Tablet", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Tablet), VMManager::Display::Name::Tablet);
    inputSection->addSection("Joystick", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Joystick), VMManager::Display::Name::Joystick);

    // Ports
    portsSection->clear();
    portsSection->addSection("Serial ports", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Serial), VMManager::Display::Name::Serial);
    portsSection->addSection("Parallel ports", passed_sysconfig->getDisplayValue(VMManager::Display::Name::Parallel), VMManager::Display::Name::Parallel);

    // Other devices
    otherSection->clear();
    otherSection->addSection("ISA RTC", passed_sysconfig->getDisplayValue(VMManager::Display::Name::IsaRtc), VMManager::Display::Name::IsaRtc);
    otherSection->addSection("ISA RAM", passed_sysconfig->getDisplayValue(VMManager::Display::Name::IsaMem), VMManager::Display::Name::IsaMem);
    otherSection->addSection("ISA ROM", passed_sysconfig->getDisplayValue(VMManager::Display::Name::IsaRom), VMManager::Display::Name::IsaRom);
    otherSection->addSection("PCMCIA", passed_sysconfig->getDisplayValue(VMManager::Display::Name::PCMCIA), VMManager::Display::Name::PCMCIA);

    videoSection->setSections();
    storageSection->setSections();
    audioSection->setSections();
    networkSection->setSections();
    inputSection->setSections();
    portsSection->setSections();
    otherSection->setSections();
}

void
VMManagerDetails::updateScreenshots(VMManagerSystem *passed_sysconfig)
{
    previewImage = {};
    browsingScreenshots = false;
    // Disable screenshot navigation buttons by default
    ui->screenshotNext->setEnabled(false);
    ui->screenshotPrevious->setEnabled(false);

    // Different actions are taken depending on the existence and number of screenshots
    screenshots = passed_sysconfig->getScreenshots();
    if (!screenshots.empty()) {
        ui->screenshot->setFrameStyle(QFrame::NoFrame);
        ui->screenshot->setEnabled(true);
        if (screenshots.size() > 1) {
            ui->screenshotNext->setEnabled(true);
            ui->screenshotPrevious->setEnabled(true);
        }
#ifdef Q_OS_WINDOWS
        ui->screenshot->setStyleSheet("");
#endif
        if (QFileInfo::exists(screenshots.last().filePath())) {
            screenshotIndex = screenshots.size() - 1;
            const QPixmap pic(screenshots.at(screenshotIndex).filePath());
            ui->screenshot->setPixmap(pic.scaled(240, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }
    } else {
        ui->screenshotNext->setEnabled(false);
        ui->screenshotPrevious->setEnabled(false);
        ui->screenshot->setPixmap(QString());
        ui->screenshot->setFixedSize(240, 160);
        ui->screenshot->setFrameStyle(QFrame::Box | QFrame::Sunken);
        ui->screenshot->setText(tr("No screenshot"));
        ui->screenshot->setEnabled(false);
        ui->screenshot->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    }
}

void
VMManagerDetails::updateProcessStatus()
{
    if (!sysconfig)
        return;
    refreshPreview();
    const bool running     = sysconfig->process->state() == QProcess::ProcessState::Running;
    QString    status_text = running ? QString(Preferences::languageIdToCode(lang_id).startsWith("fr-") ? "%1 : PID %2" : "%1: PID %2").arg(tr("Running"), QString::number(sysconfig->process->processId())) : tr("Not running");
    status_text.append(sysconfig->window_obscured ? QString(" (%1)").arg(tr("Waiting")) : "");
    const bool statusInTable = machineTable && !machineTable->isColumnHidden(VMManagerModel::State);
    ui->statusLabel->setVisible(!statusInTable || running);
    ui->statusLabel->setText(statusInTable ? tr("PID %1").arg(sysconfig->process->processId()) : status_text);
    resetButton->setEnabled(running);
    stopButton->setEnabled(running);
    cadButton->setEnabled(running);
    if (running) {
        if (sysconfig->getProcessStatus() == VMManagerSystem::ProcessStatus::Running) {
            startPauseButton->setIcon(pauseIcon);
            startPauseButton->setToolTip(tr("Pause"));
        } else {
            startPauseButton->setIcon(runIcon);
            startPauseButton->setToolTip(tr("Continue"));
        }

        disconnect(startPauseButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::pauseButtonPressed);
        disconnect(startPauseButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::startButtonPressed);
        connect(startPauseButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::pauseButtonPressed);
    } else {
        startPauseButton->setIcon(runIcon);
        disconnect(startPauseButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::pauseButtonPressed);
        disconnect(startPauseButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::startButtonPressed);
        connect(startPauseButton, &QToolButton::clicked, sysconfig, &VMManagerSystem::startButtonPressed);
        startPauseButton->setToolTip(tr("Start"));
    }

    if (sysconfig->window_obscured) {
        resetButton->setDisabled(true);
        stopButton->setDisabled(true);
        cadButton->setDisabled(true);
        startPauseButton->setDisabled(true);
        configureButton->setDisabled(true);
    } else {
        configureButton->setDisabled(false);
        startPauseButton->setDisabled(false);
    }
}

void
VMManagerDetails::updateWindowStatus()
{
    qInfo("Window status changed: %i", sysconfig->window_obscured);
    updateProcessStatus();
}

#ifdef Q_OS_WINDOWS
void
VMManagerDetails::updateStyle()
{
    /* Reapply the stylesheets so that they pick up the new palette */
    ui->ssNavTBHolder->setStyleSheet("");
    ui->ssNavTBHolder->setStyleSheet(TOOLBUTTON_STYLESHEET);
    ui->toolButtonHolder->setStyleSheet("");
    ui->toolButtonHolder->setStyleSheet(TOOLBUTTON_STYLESHEET);

    emit styleUpdated();
}
#endif

QWidget *
VMManagerDetails::createHorizontalLine(const int leftSpacing, const int rightSpacing)
{
    const auto container = new QWidget;
    const auto hLayout   = new QHBoxLayout(container);

    hLayout->addSpacing(leftSpacing);

    const auto line = new QFrame();
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);

    hLayout->addWidget(line);
    hLayout->addSpacing(rightSpacing);
    hLayout->setContentsMargins(0, 5, 0, 5);

    return container;
}

void
VMManagerDetails::saveNotes() const
{
    if (sysconfig)
        sysconfig->setNotes(ui->notesTextEdit->toPlainText());
}

void
VMManagerDetails::nextScreenshot()
{
    if (screenshots.isEmpty())
        return;
    previewImage = {};
    browsingScreenshots = true;
    previewTimer.stop();
    screenshotIndex = (screenshotIndex + 1) % screenshots.size();
    const QPixmap pic(screenshots.at(screenshotIndex).filePath());
    ui->screenshot->setPixmap(pic.scaled(240, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

void
VMManagerDetails::previousScreenshot()
{
    if (screenshots.isEmpty())
        return;
    previewImage = {};
    browsingScreenshots = true;
    previewTimer.stop();
    screenshotIndex = screenshotIndex == 0 ? screenshots.size() - 1 : screenshotIndex - 1;
    const QPixmap pic(screenshots.at(screenshotIndex).filePath());
    ui->screenshot->setPixmap(pic.scaled(240, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

bool
VMManagerDetails::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == ui->screenshot && event->type() == QEvent::Paint && !previewImage.isNull()) {
        // Keep only the current frame. QLabel stores pixmaps as icons and
        // repeated updates can fill the application-wide pixmap cache.
        QPainter painter(ui->screenshot);
        const auto size = ui->screenshot->size() - previewImage.size();
        painter.drawImage(size.width() / 2, size.height() / 2, previewImage);
        return true;
    }
    if (watched == ui->screenshot || watched == window()) {
        if (event->type() == QEvent::Hide)
            previewTimer.stop();
        else if (event->type() == QEvent::Show || event->type() == QEvent::WindowStateChange)
            refreshPreview();
        else if (watched == ui->screenshot && event->type() == QEvent::MouseButtonRelease &&
                 static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton && sysconfig) {
            browsingScreenshots = false;
            refreshPreview();
            sysconfig->activateMachine();
        }
    }
    if (watched->isWidgetType() && event->type() == QEvent::FocusOut) {
        // Make sure it's the textedit
        if (const auto *textEdit = qobject_cast<QPlainTextEdit *>(watched); textEdit) {
            saveNotes();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void
VMManagerDetails::detachMachine()
{
    previewTimer.stop();
    previewImage = {};
    if (!sysconfig)
        return;
    disconnect(sysconfig, nullptr, this, nullptr);
    disconnect(sysconfig->process, nullptr, this, nullptr);
    for (auto *button : {startPauseButton, resetButton, stopButton, configureButton, cadButton})
        disconnect(button, nullptr, sysconfig, nullptr);
    sysconfig.clear();
}

void
VMManagerDetails::setPreviewInterval(int ms)
{
    previewInterval = ms;
    previewTimer.stop();
    if (sysconfig) {
        updateScreenshots(sysconfig);
        refreshPreview();
    }
}

void
VMManagerDetails::refreshPreview()
{
    if (!sysconfig)
        return;
    const bool running = sysconfig->isProcessRunning() && !sysconfig->isSettingsOnly();
    const bool live = running && !browsingScreenshots && previewInterval > 0 && isVisible()
                   && ui->screenshot->isVisible() && !window()->isMinimized();
    if (live && !previewTimer.isActive()) {
        previewTimer.start(qBound(250, previewInterval, 5000));
        sysconfig->requestPreview();
    } else if (!live)
        previewTimer.stop();
    ui->screenshot->setCursor(running ? Qt::PointingHandCursor : Qt::ArrowCursor);
    ui->screenshot->setToolTip(running ? tr("Show the virtual machine window") : QString());
    showPreview();
}

void
VMManagerDetails::showPreview()
{
    if (!sysconfig || !previewInterval || browsingScreenshots || sysconfig->lastPreview.isEmpty()
        || !isVisible() || window()->isMinimized())
        return;
    QBuffer data(&sysconfig->lastPreview);
    data.open(QIODevice::ReadOnly);
    QImageReader reader(&data, "PNG");
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > 240 || size.height() > 160)
        return;
    const auto image = reader.read();
    if (image.isNull())
        return;
    ui->screenshot->setEnabled(true);
    ui->screenshot->setFrameStyle(QFrame::NoFrame);
    previewImage = image;
    ui->screenshot->update();
    ui->screenshotNext->setEnabled(!screenshots.isEmpty());
    ui->screenshotPrevious->setEnabled(!screenshots.isEmpty());
}
