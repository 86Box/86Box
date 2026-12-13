/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          86Box VM manager main window
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include "qt_vmmanager_mainwindow.hpp"
#include "qt_vmmanager_main.hpp"
#include "ui_qt_vmmanager_mainwindow.h"
#ifdef UPDATE_CHECK
#    include "qt_updatecheckdialog.hpp"
#endif
#include "qt_about.hpp"
#include "qt_preferences.hpp"
#include "qt_util.hpp"
#include "qt_defs.hpp"

#include <QCheckBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QScrollArea>
#include <QStyle>
#include <QStyleHints>
#include <QToolButton>

extern "C" {
extern void config_load_global();
extern void config_save_global();
}

VMManagerMainWindow          *vmm_main_window = nullptr;

VMManagerMainWindow::
    VMManagerMainWindow(QWidget *parent)
    : ui(new Ui::VMManagerMainWindow)
    , vmm(new VMManagerMain(this))
    , statusLeft(new QLabel)
    , statusRight(new QLabel)
{
    ui->setupUi(this);

    vmm_main_window = this;

    runIcon = QIcon(":/menuicons/qt/icons/run.ico");
    pauseIcon = QIcon(":/menuicons/qt/icons/pause.ico");

    // Connect signals from the VMManagerMain widget
    connect(vmm, &VMManagerMain::selectionOrStateChanged, this, &VMManagerMainWindow::vmmStateChanged);

    setWindowTitle(tr("%1 VM Manager").arg(EMU_NAME));
    setCentralWidget(vmm);

    // Keep the search box and machine list in their usual places.
    auto *welcome = new QScrollArea;
    welcome->setObjectName("welcomePage");
    welcome->setWidgetResizable(true);
    welcome->setFrameShape(QFrame::NoFrame);
    auto *body = new QWidget;
    welcome->setWidget(body);
    vmm->setWelcomePage(welcome);

    auto *content = new QGridLayout(body);
    content->setContentsMargins(28, 28, 28, 18);
    content->setHorizontalSpacing(12);
    content->setVerticalSpacing(8);
    content->setColumnStretch(1, 1);
    auto *logo = new QLabel;
    logo->setPixmap(QIcon(EMU_ICON_PATH).pixmap(32, 32));
    content->addWidget(logo, 0, 0);
    auto *heading = new QLabel;
    QFont titleFont = font();
    if (titleFont.pointSizeF() > 0)
        titleFont.setPointSizeF(1.8 * titleFont.pointSizeF());
    else
        titleFont.setPixelSize(qRound(1.8 * titleFont.pixelSize()));
    titleFont.setBold(true);
    heading->setFont(titleFont);
    content->addWidget(heading, 0, 1);
    auto *intro = new QLabel;
    intro->setWordWrap(true);
    content->addWidget(intro, 1, 1);
    content->setRowMinimumHeight(2, 8);

    auto addCommand = [content](int row, const QIcon &icon, const char *name) {
        auto *button = new QToolButton;
        button->setObjectName(name);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::StrongFocus);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setIconSize(QSize(24, 24));
        button->setIcon(icon);
        content->addWidget(button, row, 1, Qt::AlignLeft);
        return button;
    };
    auto *create = addCommand(3, ui->actionNew_Machine->icon(), "welcomeNew");
    auto *browse = addCommand(4, QIcon(":/settings/qt/icons/machine.ico"), "welcomeMachines");
    auto *prefs = addCommand(5, ui->actionSettings->icon(), "welcomePreferences");
    auto *rule = new QFrame;
    rule->setFrameShape(QFrame::HLine);
    rule->setFrameShadow(QFrame::Sunken);
    content->addWidget(rule, 6, 1);
    auto *docs = addCommand(7, style()->standardIcon(QStyle::SP_FileDialogDetailedView), "welcomeDocs");
    auto *about = addCommand(8, QIcon(EMU_ICON_PATH), "welcomeAbout");
    content->setRowStretch(9, 1);
    auto *startup = new QCheckBox;
    startup->setObjectName("welcomeStartup");
    content->addWidget(startup, 10, 0, 1, 2);
    const auto translateWelcome = [=] {
        heading->setText(tr("Welcome to %1").arg(EMU_NAME));
        intro->setText(tr("Create a new machine or select one from the list. Double-click a machine to start it."));
        create->setText(ui->actionNew_Machine->text());
        browse->setText(tr("Show machine details"));
        prefs->setText(ui->actionPreferences->text());
        docs->setText(ui->actionDocumentation->text());
        about->setText(ui->actionAbout_86Box->text());
        startup->setText(tr("Show this screen on startup"));
    };
    translateWelcome();
    connect(this, &VMManagerMainWindow::languageUpdated, this, translateWelcome);
    connect(ui->actionWelcome, &QAction::toggled, this, [=](bool visible) {
        vmm->showWelcome(visible);
        if (visible)
            create->setFocus();
    });
    connect(vmm, &VMManagerMain::machineChosen, this, [this] { ui->actionWelcome->setChecked(false); });
    connect(create, &QToolButton::clicked, ui->actionNew_Machine, &QAction::trigger);
    connect(browse, &QToolButton::clicked, this, [this] { ui->actionWelcome->setChecked(false); });
    connect(prefs, &QToolButton::clicked, ui->actionPreferences, &QAction::trigger);
    connect(docs, &QToolButton::clicked, ui->actionDocumentation, &QAction::trigger);
    connect(about, &QToolButton::clicked, ui->actionAbout_86Box, &QAction::trigger);
    VMManagerConfig startConfig(VMManagerConfig::ConfigType::General);
    startup->setChecked(startConfig.getStringValue("show_welcome") != "0");
    connect(startup, &QCheckBox::toggled, this, [](bool enabled) {
        VMManagerConfig(VMManagerConfig::ConfigType::General).setStringValue("show_welcome", enabled ? "1" : "0");
    });

    // Set up the buttons
    connect(ui->actionNew_Machine, &QAction::triggered, this, [this] {
        ui->actionWelcome->setChecked(false);
        vmm->newMachineWizard();
    });
    connect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::startButtonPressed);
    connect(ui->actionSettings, &QAction::triggered, vmm, &VMManagerMain::settingsButtonPressed);
    connect(ui->actionHard_Reset, &QAction::triggered, vmm, &VMManagerMain::restartButtonPressed);
    connect(ui->actionForce_Shutdown, &QAction::triggered, vmm, &VMManagerMain::shutdownForceButtonPressed);
    connect(ui->actionCtrl_Alt_Del, &QAction::triggered, vmm, &VMManagerMain::cadButtonPressed);

// Set up menu actions
// (Disable this if updates are not checked for)
#ifndef UPDATE_CHECK
    ui->actionCheck_for_updates->setVisible(false);
#else
    connect(ui->actionCheck_for_updates, &QAction::triggered, this, &VMManagerMainWindow::checkForUpdatesTriggered);
#endif

    // Set up the toolbar
    ui->actionStartPause->setEnabled(false);
    ui->actionStartPause->setIcon(runIcon);
    ui->actionStartPause->setText(tr("Start"));
    ui->actionStartPause->setToolTip(tr("Start"));
    ui->actionHard_Reset->setEnabled(false);
    ui->actionForce_Shutdown->setEnabled(false);
    ui->actionCtrl_Alt_Del->setEnabled(false);
    ui->actionSettings->setEnabled(false);

    // Preferences
    connect(ui->actionPreferences, &QAction::triggered, this, &VMManagerMainWindow::preferencesTriggered);

    // Status bar widgets
    statusLeft->setAlignment(Qt::AlignLeft);
    statusRight->setAlignment(Qt::AlignRight);
    ui->statusbar->addPermanentWidget(statusLeft, 1);
    ui->statusbar->addPermanentWidget(statusRight, 1);
    connect(vmm, &VMManagerMain::updateStatusLeft, this, &VMManagerMainWindow::setStatusLeft);
    connect(vmm, &VMManagerMain::updateStatusRight, this, &VMManagerMainWindow::setStatusRight);

    // Inform the main view when preferences are updated
    connect(this, &VMManagerMainWindow::preferencesUpdated, vmm, &VMManagerMain::onPreferencesUpdated);
    connect(this, &VMManagerMainWindow::languageUpdated, vmm, &VMManagerMain::onLanguageUpdated);
#ifdef HAS_COLOR_SCHEME_HINT
    connect(this, &VMManagerMainWindow::preferencesUpdated, []() { util::applyColorScheme(); });
#endif
    /* After the color scheme, which the default style may depend on */
    connect(this, &VMManagerMainWindow::preferencesUpdated, []() { util::applyStyle(); });
#ifdef Q_OS_WINDOWS
    connect(this, &VMManagerMainWindow::darkModeUpdated, vmm, &VMManagerMain::onDarkModeUpdated);
#    ifdef HAS_COLOR_SCHEME_HINT
    /* Queued, as the palette still is the old one when the change is signaled */
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, &VMManagerMainWindow::updateDarkMode, Qt::QueuedConnection);
#    endif
#endif

    {
        auto config = new VMManagerConfig(VMManagerConfig::ConfigType::General);
        ui->actionHide_tool_bar->setChecked(!!config->getStringValue("hide_tool_bar").toInt());
        if (ui->actionHide_tool_bar->isChecked())
            ui->toolBar->setVisible(false);
        if (vmm_window_remember) {
            QString coords = config->getStringValue("window_coordinates");
            if (!coords.isEmpty()) {
                QStringList list = coords.split(',');
                for (auto &cur : list) {
                    cur = cur.trimmed();
                }
                QRect geom;
                geom.setX(list[0].toInt());
                geom.setY(list[1].toInt());
                geom.setWidth(list[2].toInt());
                geom.setHeight(list[3].toInt());

                setGeometry(geom);
            }

            if (!!config->getStringValue("window_maximized").toInt()) {
                setWindowState(windowState() | Qt::WindowMaximized);
            }

            QString splitter = config->getStringValue("window_splitter");
            if (!splitter.isEmpty()) {
                QStringList list = splitter.split(',');
                for (auto &cur : list) {
                    cur = cur.trimmed();
                }
                QList<int> paneSizes;
                paneSizes.append(list[0].toInt());
                paneSizes.append(list[1].toInt());

                vmm->setPaneSizes(paneSizes);
            }
        } else {
            config->setStringValue("window_coordinates", "");
            config->setStringValue("window_maximized", "");
            config->setStringValue("window_splitter", "");
        }
        delete config;
    }
    ui->actionWelcome->setChecked(startup->isChecked());
}

VMManagerMainWindow::~VMManagerMainWindow()
    = default;

void
VMManagerMainWindow::vmmStateChanged(const VMManagerSystem *sysconfig) const
{
    if (sysconfig == nullptr || ui->actionWelcome->isChecked()) {
        // This doubles both as a safety check and a way to disable
        // all machine-related buttons when no machines are present
        ui->actionStartPause->setEnabled(false);
        ui->actionSettings->setEnabled(false);
        ui->actionHard_Reset->setEnabled(false);
        ui->actionForce_Shutdown->setEnabled(false);
        ui->actionCtrl_Alt_Del->setEnabled(false);
        return;
    }
    const bool running = sysconfig->process->state() == QProcess::ProcessState::Running;

    if (running) {
        if (sysconfig->getProcessStatus() == VMManagerSystem::ProcessStatus::Running) {
            ui->actionStartPause->setIcon(pauseIcon);
            ui->actionStartPause->setText(tr("&Pause"));
            ui->actionStartPause->setToolTip(tr("Pause"));
            ui->actionStartPause->setIconText(tr("Pause"));
        } else {
            ui->actionStartPause->setIcon(runIcon);
            ui->actionStartPause->setText(tr("&Continue"));
            ui->actionStartPause->setToolTip(tr("Continue"));
            ui->actionStartPause->setIconText(tr("Continue"));
        }
        disconnect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::startButtonPressed);
        disconnect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::pauseButtonPressed);
        connect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::pauseButtonPressed);
    } else {
        ui->actionStartPause->setIcon(runIcon);
        ui->actionStartPause->setText(tr("&Start"));
        ui->actionStartPause->setToolTip(tr("Start"));
        ui->actionStartPause->setIconText(tr("Start"));
        disconnect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::pauseButtonPressed);
        disconnect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::startButtonPressed);
        connect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::startButtonPressed);
    }

    ui->actionStartPause->setEnabled(!sysconfig->window_obscured);
    ui->actionSettings->setEnabled(!sysconfig->window_obscured);
    ui->actionHard_Reset->setEnabled(sysconfig->window_obscured ? false : running);
    ui->actionForce_Shutdown->setEnabled(sysconfig->window_obscured ? false : running);
    ui->actionCtrl_Alt_Del->setEnabled(sysconfig->window_obscured ? false : running);
}
void
VMManagerMainWindow::preferencesTriggered()
{
    bool machinesRunning = (vmm->getActiveMachineCount() > 0);
    /* Another instance may have changed the preferences since they were loaded. */
    config_load_global();
    auto old_vmm_path = QString(vmm_path_cfg);
    Preferences prefs(true, machinesRunning, this);
    const bool accepted = (prefs.exec() == QDialog::Accepted);

    /* Applied even when cancelled, as they were still reloaded. */
    emit preferencesUpdated();
    updateLanguage();

    if (accepted) {
        /* Only the saved preferences are passed on to the running machines */
        vmm->sendGlobalConfigurationChanged();

        auto new_vmm_path = QString(vmm_path_cfg);
        if (!machinesRunning && (new_vmm_path != old_vmm_path)) {
            qDebug() << "Machine path changed: old path " << old_vmm_path << ", new path " << new_vmm_path;
            strncpy(vmm_path, vmm_path_cfg, sizeof(vmm_path));
            vmm->reload();
        }
    }
}

void
VMManagerMainWindow::updateSettings()
{
    config_load_global();
    emit preferencesUpdated();
    updateLanguage();
}

void
VMManagerMainWindow::saveSettings() const
{
    const auto currentSelection = vmm->getCurrentSelection();
    const auto config           = new VMManagerConfig(VMManagerConfig::ConfigType::General);
    config->setStringValue("last_selection", currentSelection);
    config->setStringValue("hide_tool_bar", (ui->toolBar->isVisible() ? "0" : "1"));
    if (vmm_window_remember) {
        config->setStringValue("window_coordinates", QString::asprintf("%i, %i, %i, %i", this->geometry().x(), this->geometry().y(), this->geometry().width(), this->geometry().height()));
        config->setStringValue("window_maximized", this->isMaximized() ? "1" : "");
        config->setStringValue("window_splitter", QString::asprintf("%i, %i", vmm->getPaneSizes()[0], vmm->getPaneSizes()[1]));
    } else {
        config->setStringValue("window_coordinates", "");
        config->setStringValue("window_maximized", "");
        config->setStringValue("window_splitter", "");
    }
    // Sometimes required to ensure the settings save before the app exits
    config->sync();
}

void
VMManagerMainWindow::updateLanguage()
{
    Preferences::loadTranslators(QCoreApplication::instance());
    Preferences::reloadStrings();
    ui->retranslateUi(this);
    setWindowTitle(tr("%1 VM Manager").arg(EMU_NAME));
    emit languageUpdated();
}

#ifdef Q_OS_WINDOWS
void
VMManagerMainWindow::updateDarkMode()
{
    emit darkModeUpdated();
}
#endif

void
VMManagerMainWindow::changeEvent(QEvent *event)
{
#ifdef Q_OS_WINDOWS
    if (event->type() == QEvent::LanguageChange) {
        QApplication::setFont(QFont(Preferences::getUIFont()));
    }
#endif
    QWidget::changeEvent(event);
}

void
VMManagerMainWindow::closeEvent(QCloseEvent *event)
{
    int running = vmm->getActiveMachineCount();
    if (running > 0) {
        QMessageBox warningbox(QMessageBox::Icon::Warning, tr("%1 VM Manager").arg(EMU_NAME), tr("%n machine(s) are currently active. Are you sure you want to exit the VM manager anyway?", "", running), QMessageBox::Yes | QMessageBox::No, this);
        warningbox.exec();
        if (warningbox.result() == QMessageBox::No) {
            event->ignore();
            return;
        }
    }
    saveSettings();
    QMainWindow::closeEvent(event);
}

void
VMManagerMainWindow::setStatusLeft(const QString &text) const
{
    statusLeft->setText(text);
}

void
VMManagerMainWindow::setStatusRight(const QString &text) const
{
    statusRight->setText(text);
}

void
VMManagerMainWindow::on_actionHide_tool_bar_triggered()
{
    const auto config = new VMManagerConfig(VMManagerConfig::ConfigType::General);
    int isHidden = config->getStringValue("hide_tool_bar").toInt();
    ui->toolBar->setVisible(!!isHidden);
    config->setStringValue("hide_tool_bar", (isHidden ? "0" : "1"));
}

#ifdef UPDATE_CHECK
void
VMManagerMainWindow::checkForUpdatesTriggered()
{
    auto updateChannel = UpdateCheck::UpdateChannel::CI;
#    ifdef RELEASE_BUILD
    updateChannel = UpdateCheck::UpdateChannel::Stable;
#    endif
    const auto updateCheck = new UpdateCheckDialog(updateChannel, this);
    updateCheck->exec();
}
#endif

void
VMManagerMainWindow::on_actionExit_triggered()
{
    this->close();
}

void
VMManagerMainWindow::on_actionAbout_Qt_triggered()
{
    QApplication::aboutQt();
}

void
VMManagerMainWindow::on_actionAbout_86Box_triggered()
{
    const auto msgBox = new About(this);
    msgBox->exec();
}

void
VMManagerMainWindow::on_actionDocumentation_triggered()
{
    QDesktopServices::openUrl(QUrl(EMU_DOCS_URL));
}

void
VMManagerMainWindow::startBackgroundDiscovery()
{
    if (vmm) {
        const auto config = new VMManagerConfig(VMManagerConfig::ConfigType::General);
        const auto lastSelection = config->getStringValue("last_selection");
        delete config;
        vmm->loadFromCache(lastSelection);
        vmm->startBackgroundDiscovery();
    }
}
