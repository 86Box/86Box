/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Main window module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *          Teemu Korhonen
 *          dob205
 *          Marcos Alves
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2021-2022 Teemu Korhonen
 *          Copyright 2022 dob205
 *          Copyright 2026 Marcos Alves
 */
#include <QDebug>

#include "qt_mainwindow.hpp"
#include <atomic>
#include "ui_qt_mainwindow.h"

#include "qt_specifydimensions.h"
#include "qt_soundgain.hpp"
#include "qt_midilcd.hpp"
#include "qt_softkeyboard.hpp"
#include "qt_preferences.hpp"
#include "qt_video_input.hpp"
#include "qt_models_common.hpp"
#include "qt_busdevicelist.hpp"
#include "qt_memoryviewer.hpp"

#include <QPointer>

#include "qt_rendererstack.hpp"
#include "qt_video_output.hpp"
#include "qt_recording.hpp"
#include "qt_renderercommon.hpp"

#include "qt_cgasettingsdialog.hpp"

#include "qt_defs.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/keyboard.h>
#include <86box/plat.h>
#include <86box/ui.h>
#include <86box/runctl.h>
#include <86box/video.h>
#include <86box/vid_video_input.h>
#include <86box/input_routing.h>
#include <86box/mouse.h>
#include <86box/machine.h>
#include <86box/vid_ega.h>
#include <86box/version.h>
#include <86box/timer.h>
#include <86box/apm.h>
#include <86box/nvr.h>
#include <86box/renderdefs.h>
#include <86box/midi.h>
#include <86box/midi_lcd.h>
#ifdef USE_RTMIDI
#    include <86box/midi_rtmidi.h>
#endif

#ifdef USE_VNC
#    include <86box/vnc.h>
#endif

extern int qt_nvr_save(void);

#ifdef MTR_ENABLED
#    include <minitrace/minitrace.h>
#endif

/* to avoid including the entire cpu.h */
extern void nmi_raise(void);
extern int  cpu_turbo_button_available(void);
extern int  cpu_turbo_button_get(void);
extern void cpu_turbo_button_set(int turbo);

extern bool cpu_thread_running;
};

#include <QGuiApplication>
#include <QWindow>
#include <QTimer>
#include <QThread>
#include <QKeyEvent>
#include <QShortcut>
#include <QMessageBox>
#include <QFocusEvent>
#include <QApplication>
#include <QPushButton>
#include <QDesktopServices>
#include <QUrl>
#include <QMenuBar>
#include <QCheckBox>
#ifdef RDV2X_DEBUG_MENU
#    include <QDialogButtonBox>
#    include <QDoubleSpinBox>
#    include <QFormLayout>
#    include <QSpinBox>
#    include <86box/vid_rdv2x_debug.h>
#endif
#include <QActionGroup>
#include <QOpenGLContext>
#include <QScreen>
#include <QString>
#include <QDir>
#include <QSysInfo>
#include <QEventLoop>
#if QT_CONFIG(vulkan)
#    include <QVulkanInstance>
#    include <QVulkanFunctions>
#endif

void qt_set_sequence_auto_mnemonic(bool b);

#include <array>
#include <utility>
#include <memory>
#include <unordered_map>

#include "qt_settings.hpp"
#include "qt_settingsexpansion.hpp"
#include <QToolButton>
#include <QFontDatabase>
extern "C" {
#include <86box/mem.h>
#include <86box/rom.h>
#ifdef PHYSICAL_STORAGE
#    include <86box/storage_physics.h>
#endif
int acpi_front_button_handled(void);
void acpi_front_override(void);
}
#include "qt_about.hpp"
#include "qt_pccard_menu.hpp"
#include "qt_machinestatus.hpp"
#include "qt_mediamenu.hpp"
#include "qt_util.hpp"
#include "qt_osd.hpp"

#if defined __unix__ && !defined __HAIKU__
#    ifndef Q_OS_MACOS
#        include "evdev_keyboard.hpp"
#    endif
#    ifdef XKBCOMMON
#        include "xkbcommon_keyboard.hpp"
#        ifdef XKBCOMMON_X11
#            include "xkbcommon_x11_keyboard.hpp"
#        endif
#        ifdef WAYLAND
#            include "xkbcommon_wl_keyboard.hpp"
#        endif
#    endif
#    include <X11/Xlib.h>
#    include <X11/keysym.h>
#    undef KeyPress
#    undef KeyRelease
#    ifdef None
#        undef None
#    endif
#endif

#if defined Q_OS_UNIX && !defined Q_OS_HAIKU && !defined Q_OS_MACOS
#    include <qpa/qplatformwindow.h>
#    include "x11_util.h"
#endif

#ifdef Q_OS_MACOS
#    include "cocoa_keyboard.hpp"
// The namespace is required to avoid clashing typedefs; we only use this
// header for its #defines anyway.
namespace IOKit {
#    include <IOKit/hidsystem/IOLLEvent.h>
}
#endif

#ifdef __HAIKU__
#    include <os/AppKit.h>
#    include <os/InterfaceKit.h>
#    include "be_keyboard.hpp"

extern MainWindow *main_window;
QShortcut         *windowedShortcut;

filter_result
keyb_filter(BMessage *message, BHandler **target, BMessageFilter *filter)
{
    if (message->what == B_KEY_DOWN || message->what == B_KEY_UP
        || message->what == B_UNMAPPED_KEY_DOWN || message->what == B_UNMAPPED_KEY_UP) {
        int key_state = 0, key_scancode = 0;
        key_state = message->what == B_KEY_DOWN || message->what == B_UNMAPPED_KEY_DOWN;
        message->FindInt32("key", &key_scancode);
        QGuiApplication::postEvent(main_window, new QKeyEvent(key_state ? QEvent::KeyPress : QEvent::KeyRelease, 0, QGuiApplication::keyboardModifiers(), key_scancode, 0, 0));
        if (key_scancode == 0x68 && key_state) {
            QGuiApplication::postEvent(main_window, new QKeyEvent(QEvent::KeyRelease, 0, QGuiApplication::keyboardModifiers(), key_scancode, 0, 0));
        }
    }
    return B_DISPATCH_MESSAGE;
}

static BMessageFilter *filter;
#endif

#include <86box/cpu_events.h>

extern void     qt_mouse_capture(int);
extern "C" int  startblit_timeout(int timeout_ms);
extern void     qt_update_tablet_cursor();
extern "C" void qt_blit(int x, int y, int w, int h, monitor_t *monitor);

extern MainWindow *main_window;

int main_window_blocked = 0;
int exiting_manually    = 0;

#ifdef Q_OS_WINDOWS
static bool
canProcessUiEventsInCurrentState()
{
    const bool has_modal_widget  = QApplication::activeModalWidget() != nullptr;
    const bool has_settings_open = main_window && (main_window->findChild<Settings *>() != nullptr);
    return !cpu_thread_run || dopause || has_modal_widget || has_settings_open || main_window_blocked;
}

static void
processEventsOnlyWhenPausedOrModal()
{
    if (!canProcessUiEventsInCurrentState())
        return;
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents | QEventLoop::ExcludeSocketNotifiers);
}
#endif

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , renderers(1)
    , ui(new Ui::MainWindow)
    , appliedVideoInputFfmpegPath(qt_video_input_ffmpeg_executable(QString::fromUtf8(video_input_ffmpeg)).toUtf8())
{
    mm             = std::make_shared<MediaMenu>(this);
    MediaMenu::ptr = mm;
    status         = std::make_unique<MachineStatus>(this);

#ifdef __HAIKU__
    filter = new BMessageFilter(B_PROGRAMMED_DELIVERY, B_ANY_SOURCE, keyb_filter);
    ((BWindow *) this->winId())->AddFilter(filter);
#endif
    setUnifiedTitleAndToolBarOnMac(true);
    extern MainWindow *main_window;
    main_window = this;
    ui->setupUi(this);
    ui->stackedWidget->monitor()->ui_data = ui->stackedWidget;
    connect(qApp, &QGuiApplication::screenAdded, this, [this] {
        if (video_fullscreen)
            updateSecondaryFullscreen();
    });
    connect(qApp, &QGuiApplication::screenRemoved, this, [this] {
        if (video_fullscreen)
            QTimer::singleShot(0, this, &MainWindow::updateSecondaryFullscreen);
    });
    mainMonitorActions = new QActionGroup(this);
    connect(mainMonitorActions, &QActionGroup::triggered, this, [this](QAction *action) {
        setMainWindowMonitor(action->data().toInt());
    });
    updateMainMonitorMenu();
    updateSecondaryMonitorsMenu();
    /* Devices name their monitors after the windows exist, so label on opening. */
    connect(ui->menuMain_monitor, &QMenu::aboutToShow, this, &MainWindow::updateMainMonitorMenu);
    connect(ui->menuSecondary_monitors, &QMenu::aboutToShow, this, &MainWindow::updateSecondaryMonitorsMenu);
    connect(ui->menuSecondary_monitors, &QMenu::triggered, this, [this](QAction *action) {
        const int slot = action->data().toInt();
        if (slot > 0 && slot < static_cast<int>(renderers.size()) && renderers[slot])
            setSecondaryWindowHidden(renderers[slot].get(), !action->isChecked());
    });
#ifdef RDV2X_DEBUG_MENU
    auto *veriteDebugMenu = ui->menuTools->addMenu(tr("Vérité Debug"));
    auto *veriteConfigure = veriteDebugMenu->addAction(tr("Dynarec Settings…"));
    connect(veriteConfigure, &QAction::triggered, this, [this] {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Vérité Dynarec Settings"));
        QFormLayout form(&dialog);
        const unsigned options = rdv86_debug_get_options();
        QCheckBox interpret(&dialog), chaining(&dialog), loops(&dialog), fold(&dialog);
        interpret.setChecked(options & RDV86_DEBUG_INTERPRET);
        chaining.setChecked(options & RDV86_DEBUG_CHAIN);
        loops.setChecked(options & RDV86_DEBUG_LOOPS);
        fold.setChecked(options & RDV86_DEBUG_FOLD);
        QSpinBox blockLimit(&dialog);
        blockLimit.setRange(2, RDV86_DEBUG_MAX_BLOCK);
        blockLimit.setValue(static_cast<int>(options >> RDV86_DEBUG_SHIFT));
        form.addRow(tr("Force interpreter"), &interpret);
        form.addRow(tr("Direct block chaining"), &chaining);
        form.addRow(tr("Compile self-loops"), &loops);
        form.addRow(tr("Optimize intermediate code"), &fold);
        form.addRow(tr("Maximum instructions per block"), &blockLimit);
        QDialogButtonBox actions(QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
                                 QDialogButtonBox::RestoreDefaults, &dialog);
        connect(&actions, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(&actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(actions.button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked,
                &dialog, [&] {
                    interpret.setChecked(false);
                    chaining.setChecked(true);
                    loops.setChecked(true);
                    fold.setChecked(true);
                    blockLimit.setValue(RDV86_DEBUG_MAX_BLOCK);
                });
        form.addRow(&actions);
        if (dialog.exec() == QDialog::Accepted) {
            unsigned updated = rdv86_debug_get_options() & RDV86_DEBUG_MULTIPASS_Z;
            updated |= static_cast<unsigned>(blockLimit.value()) << RDV86_DEBUG_SHIFT;
            if (interpret.isChecked()) updated |= RDV86_DEBUG_INTERPRET;
            if (chaining.isChecked()) updated |= RDV86_DEBUG_CHAIN;
            if (loops.isChecked()) updated |= RDV86_DEBUG_LOOPS;
            if (fold.isChecked()) updated |= RDV86_DEBUG_FOLD;
            rdv86_debug_set_options(updated);
        }
    });
    auto *veriteDepth = veriteDebugMenu->addAction(tr("Allow one depth step in multipass blending"));
    veriteDepth->setCheckable(true);
    connect(veriteDebugMenu, &QMenu::aboutToShow, this, [veriteDepth] {
        veriteDepth->setChecked((rdv86_debug_get_options() & RDV86_DEBUG_MULTIPASS_Z) != 0);
    });
    connect(veriteDepth, &QAction::triggered, this, [](bool enabled) {
        unsigned options = rdv86_debug_get_options() & ~RDV86_DEBUG_MULTIPASS_Z;
        if (enabled)
            options |= RDV86_DEBUG_MULTIPASS_Z;
        rdv86_debug_set_options(options);
    });
    auto *veriteClocks = veriteDebugMenu->addAction(tr("Clock Overrides…"));
    connect(veriteClocks, &QAction::triggered, this, [this] {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Vérité Clock Overrides"));
        QFormLayout form(&dialog);
        const rdv86_debug_clocks clocks = rdv86_debug_get_clocks();
        QDoubleSpinBox system(&dialog), memory(&dialog), pixel(&dialog);
        const auto configureClock = [](QDoubleSpinBox &input, unsigned khz) {
            input.setDecimals(1);
            input.setRange(0.0, RDV86_CLOCK_MAX_KHZ / 1000.0);
            input.setSingleStep(RDV86_CLOCK_MIN_KHZ / 1000.0);
            input.setSuffix(tr(" MHz"));
            input.setSpecialValueText(tr("Guest PLL"));
            input.setValue(khz / 1000.0);
        };
        configureClock(system, clocks.system_khz);
        configureClock(memory, clocks.memory_khz);
        configureClock(pixel, clocks.pixel_khz);
        form.addRow(tr("RISC clock (SClk)"), &system);
        form.addRow(tr("Memory clock (MClk)"), &memory);
        form.addRow(tr("Native pixel clock (PClk)"), &pixel);
        QDialogButtonBox actions(QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
                                 QDialogButtonBox::RestoreDefaults, &dialog);
        connect(&actions, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(&actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(actions.button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked,
                &dialog, [&] {
                    system.setValue(0.0);
                    memory.setValue(0.0);
                    pixel.setValue(0.0);
                });
        form.addRow(&actions);
        if (dialog.exec() == QDialog::Accepted) {
            rdv86_debug_set_clocks({static_cast<unsigned>(qRound(system.value() * 1000.0)),
                                    static_cast<unsigned>(qRound(memory.value() * 1000.0)),
                                    static_cast<unsigned>(qRound(pixel.value() * 1000.0))});
        }
    });
    auto *veriteProfile = veriteDebugMenu->addAction(tr("Log Dynarec Statistics"));
    connect(veriteProfile, &QAction::triggered, this, &rdv86_debug_request_profile);
#endif
    updateMenuKeyboardState();
    status->setSoundMenu(ui->menuSound);
    midiOutGroup = new QActionGroup(this);
    midiOutGroup->setExclusive(true);
    connect(ui->menuMIDI, &QMenu::aboutToShow, this, &MainWindow::refreshMidiOutMenu);
    connect(ui->menuSound, &QMenu::aboutToShow, this, [this] {
        midi_lcd_t lcd;

        ui->menuMIDI_command->setEnabled(midi_out_device_is_open());
        midi_lcd_get(&lcd);
        ui->actionMIDI_LCD->setEnabled((lcd.type != MIDI_LCD_NONE) || ui->actionMIDI_LCD->isChecked());
    });
    connect(ui->actionMIDI_LCD, &QAction::triggered, this, &MainWindow::showMidiLcd);
    if (config_get_int("MIDI LCD", "visible", 0))
        QTimer::singleShot(0, this, [this] { showMidiLcd(true); });
    connect(ui->actionSoftware_keyboard, &QAction::triggered, this, &MainWindow::showSoftKeyboard);
    if (config_get_int("Software Keyboard", "visible", 0))
        QTimer::singleShot(0, this, [this] { showSoftKeyboard(true); });
    const std::pair<QAction *, int> midiCommands[] = {
        { ui->actionMIDI_reset_GM,      MIDI_CMD_GM_ON         },
        { ui->actionMIDI_reset_GS,      MIDI_CMD_GS_RESET      },
        { ui->actionMIDI_reset_XG,      MIDI_CMD_XG_ON         },
        { ui->actionMIDI_reset_MT32,    MIDI_CMD_MT32_RESET    },
        { ui->actionMIDI_all_notes_off, MIDI_CMD_ALL_NOTES_OFF }
    };
    for (const auto &[action, cmd] : midiCommands) {
        connect(action, &QAction::triggered, this, [cmd = cmd] {
            runctl_sync_pause();
            midi_out_send_command(cmd);
            runctl_sync_resume();
        });
    }
    connect(ui->actionMIDI_restart_device, &QAction::triggered, this, [this] {
        switchMidiOut(midi_output_device_current);
    });
    dynarecMenu = new QMenu(this);
    dynarecMenu->addAction(ui->actionForce_interpretation);
    status->setDynarecMenu(dynarecMenu);
    pcCardMenu = new PcCardMenu(this);
    status->setPcCardMenu(pcCardMenu);
    ui->actionMute_Unmute->setText(sound_muted ? tr("&Unmute") : tr("&Mute"));
    ui->stackedWidget->setMouseTracking(true);
    statusBar()->setVisible(!hide_status_bar);

    auto    hertz_label    = new QLabel;
    QTimer *frameRateTimer = new QTimer(this);
    frameRateTimer->setInterval(1000);
    frameRateTimer->setSingleShot(false);
    connect(frameRateTimer, &QTimer::timeout, this, [this, hertz_label] {
        const auto *monitor = ui->stackedWidget->monitor();
        if (!monitor)
            return;

        const QString status = RendererStack::monitorStatus(monitor);
        hertz_label->setText(status);
        hertz_label->setToolTip(monitor->mon_dpms ? status : tr("Refresh rate"));
        hertz_label->setVisible(!status.isEmpty());
    });
    statusBar()->addPermanentWidget(hertz_label);
    frameRateTimer->start(1000);

    num_icon        = QIcon(":/settings/qt/icons/num_lock_on.ico");
    num_icon_off    = QIcon(":/settings/qt/icons/num_lock_off.ico");
    scroll_icon     = QIcon(":/settings/qt/icons/scroll_lock_on.ico");
    scroll_icon_off = QIcon(":/settings/qt/icons/scroll_lock_off.ico");
    caps_icon       = QIcon(":/settings/qt/icons/caps_lock_on.ico");
    caps_icon_off   = QIcon(":/settings/qt/icons/caps_lock_off.ico");
    kana_icon       = QIcon(":/settings/qt/icons/kana_lock_on.ico");
    kana_icon_off   = QIcon(":/settings/qt/icons/kana_lock_off.ico");

    num_label = new QLabel;
    num_label->setPixmap(num_icon_off.pixmap(QSize(16, 16)));
    num_label->setToolTip(QShortcut::tr("Num Lock"));
    statusBar()->addPermanentWidget(num_label);

    caps_label = new QLabel;
    caps_label->setPixmap(caps_icon_off.pixmap(QSize(16, 16)));
    caps_label->setToolTip(QShortcut::tr("Caps Lock"));
    statusBar()->addPermanentWidget(caps_label);

    scroll_label = new QLabel;
    scroll_label->setPixmap(scroll_icon_off.pixmap(QSize(16, 16)));
    scroll_label->setToolTip(QShortcut::tr("Scroll Lock"));
    statusBar()->addPermanentWidget(scroll_label);

    kana_label = new QLabel;
    kana_label->setPixmap(kana_icon_off.pixmap(QSize(16, 16)));
    kana_label->setToolTip(QShortcut::tr("Kana Lock"));
    statusBar()->addPermanentWidget(kana_label);

    QTimer *ledKeyboardTimer = new QTimer(this);
    ledKeyboardTimer->setTimerType(Qt::CoarseTimer);
    ledKeyboardTimer->setInterval(100);
    connect(ledKeyboardTimer, &QTimer::timeout, this, [this]() {
        static uint8_t prev_caps = 255, prev_num = 255, prev_scroll = 255, prev_kana = 255;
        uint8_t        caps, num, scroll, kana;
        keyboard_get_states(&caps, &num, &scroll, &kana);

        if (num_label->isVisible() && prev_num != num)
            num_label->setPixmap(num ? this->num_icon.pixmap(QSize(16, 16)) : this->num_icon_off.pixmap(QSize(16, 16)));
        if (caps_label->isVisible() && prev_caps != caps)
            caps_label->setPixmap(caps ? this->caps_icon.pixmap(QSize(16, 16)) : this->caps_icon_off.pixmap(QSize(16, 16)));
        if (scroll_label->isVisible() && prev_scroll != scroll)
            scroll_label->setPixmap(scroll ? this->scroll_icon.pixmap(QSize(16, 16)) : this->scroll_icon_off.pixmap(QSize(16, 16)));

        if (kana_label->isVisible() && prev_kana != kana)
            kana_label->setPixmap(kana ? this->kana_icon.pixmap(QSize(16, 16)) : this->kana_icon_off.pixmap(QSize(16, 16)));

        prev_caps   = caps;
        prev_num    = num;
        prev_scroll = scroll;
        prev_kana   = kana;
    });
    ledKeyboardTimer->start();

#ifdef Q_OS_WINDOWS
    util::setWin11RoundedCorners(this->winId(), (hide_status_bar ? false : true));
#endif
    statusBar()->setStyleSheet("QStatusBar::item {border: None; } QStatusBar QLabel { margin-right: 2px; margin-bottom: 1px; }");
    this->centralWidget()->setStyleSheet("background-color: black;");
    ui->toolBar->setVisible(!hide_tool_bar);

    auto toolbar_label_widget = new QWidget();
    auto toolbar_label_layout = new QHBoxLayout(toolbar_label_widget);
    toolbar_label_layout->setContentsMargins(0, 0, 0, 0);

    toolbar_label = new QLabel();
    toolbar_label->setMinimumWidth(0);
    toolbar_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    toolbar_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    toolbar_label_layout->addWidget(toolbar_label);
    toolbar_label_widget->setMinimumWidth(0);
    toolbar_label_widget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    ui->toolBar->addWidget(toolbar_label_widget);
    setupFrontPanel();

    this->setWindowFlag(Qt::CustomizeWindowHint, true);
    this->setWindowFlag(Qt::MSWindowsFixedSizeDialogHint, vid_resize != 1);
    this->setWindowFlag(Qt::WindowMaximizeButtonHint, vid_resize == 1);
    this->setWindowFlag(Qt::WindowFullscreenButtonHint, vid_resize == 1);

    QString vmname(vm_name);
    if (vmname.at(vmname.size() - 1) == '"' || vmname.at(vmname.size() - 1) == '\'')
        vmname.truncate(vmname.size() - 1);
    this->setWindowTitle(QString("%1 - %2 %3").arg(vmname, EMU_NAME, EMU_VERSION_FULL));

    connect(this, &MainWindow::forceInterpretationCompleted, this, [this]() {
        const auto fi_icon      = cpu_force_interpreter ? QIcon(":/menuicons/qt/icons/recompiler.ico") : QIcon(":/menuicons/qt/icons/interpreter.ico");
        const auto tooltip_text = cpu_force_interpreter ? QString(tr("Allow recompilation")) : QString(tr("Force interpretation"));
        const auto menu_text    = cpu_force_interpreter ? QString(tr("&Allow recompilation")) : QString(tr("&Force interpretation"));

        ui->actionForce_interpretation->setIcon(fi_icon);
        ui->actionForce_interpretation->setToolTip(tooltip_text);
        ui->actionForce_interpretation->setText(menu_text);
        ui->actionForce_interpretation->setChecked(cpu_force_interpreter);
        ui->actionForce_interpretation->setEnabled(cpu_use_dynarec);
    });

    connect(this, &MainWindow::hardResetCompleted, this, [this]() {
        refreshDisplayRatioActions();
        ui->actionBus_devices->setVisible(machine_has_bus(machine, MACHINE_BUS_PCI | MACHINE_BUS_MCA | MACHINE_BUS_EISA));
        ui->actionHard_reset_into_setup->setVisible(machine_pc98_has_setup_menu(machine));
        ui->actionTurbo->setVisible(cpu_turbo_button_available());
        ui->actionTurbo->setChecked(cpu_turbo_button_get());
        if (softKeyboard)
            softKeyboard->syncMachine();
        ui_update_force_interpreter();
        num_label->setVisible(hasLockLeds());
        scroll_label->setVisible(machine_has_bus(machine, MACHINE_BUS_PS2_PORTS | MACHINE_BUS_AT_KBD));
        caps_label->setVisible(hasLockLeds());
        kana_label->setVisible(hasKanaLock());

        ui->actionMouse->setEnabled(true);
        ui->actionTablet->setEnabled(true);
        ui->actionTablet_Crosshair->setEnabled(true);
        if (!mouse_both_enabled()) {
            if (!mouse_type) {
                ui->actionMouse->setDisabled(true);
                if (mouse_input_mode == 0)
                    mouse_input_mode = 1;
            }

            if (!tablet_type) {
                ui->actionTablet->setDisabled(true);
                ui->actionTablet_Crosshair->setDisabled(true);
                if (mouse_input_mode > 0)
                    mouse_input_mode = 0;
            }
        }
        updateMouseStrings();

        ui->menuInput_device->menuAction()->setVisible(tablet_type);

        qt_update_tablet_cursor();
        ui->menuTablet_tool->menuAction()->setVisible(tablet_type && (strstr(tablet_get_internal_name(tablet_type), "wacom") != NULL));

        bool enable_comp_option = false;
        video_monitor_for_each([](monitor_t *monitor, void *priv) {
            if (monitor->mon_composite)
                *static_cast<bool *>(priv) = true;
        }, &enable_comp_option);

        ui->actionCGA_composite_settings->setEnabled(enable_comp_option);

        if (mouse_input_mode == 0)
            ui->actionMouse->setChecked(1);
        if (mouse_input_mode == 1)
            ui->actionTablet->setChecked(1);
        if (mouse_input_mode == 2)
            ui->actionTablet_Crosshair->setChecked(1);
    });

    connect(this, &MainWindow::showMessageForNonQtThread, this, &MainWindow::showMessage_, Qt::QueuedConnection);

    connect(this, &MainWindow::setTitle, this, [this](const QString &title) {
        if (hide_tool_bar)
            return;
        else
            toolbar_text = title;
        toolbar_label->setText(toolbar_label->fontMetrics().elidedText(toolbar_text, Qt::ElideRight, toolbar_label->width()));
    });

    connect(this, &MainWindow::updateMenuResizeOptions, [this]() {
        ui->actionResizable_window->setEnabled(vid_resize != 2);
        ui->actionResizable_window->setChecked(vid_resize == 1);
        ui->menuWindow_scale_factor->setEnabled(vid_resize == 0);
    });

    connect(this, &MainWindow::updateWindowRememberOption, [this]() {
        ui->actionRemember_size_and_position->setChecked(window_remember);
    });

    emit updateMenuResizeOptions();

    connect(this, &MainWindow::setMouseCapture, this, [this](bool state) {
        const int old_mouse_capture = mouse_capture;
        mouse_capture               = state ? 1 : 0;

        if (mouse_capture == old_mouse_capture)
            return;

        qt_mouse_capture(mouse_capture);
        if (mouse_capture) {
            /* Capture into the window that asked for it: a secondary monitor
               window that accepts input must hold the pointer itself, or the
               pointer is locked to (Wayland) or kept warping into (X11) the
               main window while the user works in the other one. */
            auto *target    = inputRendererForCapture();
            captureRenderer = target;
            if (hook_enabled)
                this->grabKeyboard();
            if (ui->stackedWidget->mouse_capture_func) {
                QWindow *win = nullptr;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                win = target->captureWindow();
#endif
                if (!win) {
                    target->window()->createWinId();
                    win = target->window()->windowHandle();
                }
                ui->stackedWidget->mouse_capture_func(win);
            }
        } else {
            this->releaseKeyboard();
            if (ui->stackedWidget->mouse_uncapture_func) {
                ui->stackedWidget->mouse_uncapture_func();
            }
            ui->stackedWidget->unsetCursor();
            if (captureRenderer)
                captureRenderer->unsetCursor();
            captureRenderer = nullptr;
        }
        updateMenuKeyboardState();
    });

    connect(qApp, &QGuiApplication::applicationStateChanged, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationState::ApplicationActive) {
            runctl_resume(RUN_PAUSE_FOCUS);
        } else {
            if (mouse_capture)
                emit setMouseCapture(false);

            keyboard_all_up();

            if (do_auto_pause)
                runctl_pause(RUN_PAUSE_FOCUS);
        }
    });

    /* Keys go to the guest only while the main window or a renderer is
       active (keyReleaseEvent), so one held down as another of our windows
       takes over, such as the memory viewer stopping at a breakpoint, would
       never be released. Leaving the application is handled above. */
    connect(qApp, &QGuiApplication::focusWindowChanged, this, [this](QWindow *window) {
        if (window && !isMainWindowOrRendererActive())
            keyboard_all_up();
    });

    connect(this, &MainWindow::resizeContents, this, [this](int w, int h) {
        if (shownonce) {
            if (resizableonce == false)
                ui->stackedWidget->setFixedSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
            resizableonce = true;
        }
        /* Queued by the emulation thread before the switch to full screen. */
        if (video_fullscreen)
            return;
        if (!hide_status_bar) {
            statusBar()->hide();
            statusBar()->show();
        }
        if (!hide_tool_bar) {
            ui->toolBar->hide();
            ui->toolBar->show();
        }
        if (!QApplication::platformName().contains("eglfs") && vid_resize != 1) {
            /* Without HiDPI scaling the size is in device pixels. The window may come out
               a pixel larger than that, and the renderer then draws the picture without
               stretching it to fill the extra pixel. */
            if (!dpi_scale) {
                const qreal dpr = util::screenOfWidget(this)->devicePixelRatio();
                w = util::logicalSizeForPixels(w, dpr);
                h = util::logicalSizeForPixels(h, dpr);
            }

            const int modifiedHeight = h
                + menuBar()->height()
                + (statusBar()->height() * !hide_status_bar)
                + (ui->toolBar->height() * !hide_tool_bar);

            ui->stackedWidget->resize(w, h);
            setFixedSize(w, modifiedHeight);
        }
    });

    connect(this, &MainWindow::resizeContentsMonitor, this, [this](int w, int h, int id) {
        const auto *mainMonitor = ui->stackedWidget->monitor();
        if (!mainMonitor)
            return;
        const int mainId = video_monitor_id(mainMonitor);
        if (id == mainId) {
            emit resizeContents(w, h);
            return;
        }

        // When a secondary output is in the main window, its window shows monitor 1.
        const int window = id == 0 ? mainId : id;
        if (window < 0 || window >= static_cast<int>(renderers.size()) || !renderers[window])
            return;
        auto *renderer = renderers[window].get();
        const auto *monitor = renderer->monitor();
        if (!monitor || video_monitor_id(monitor) != id)
            return;

        if (renderer->isHostFullscreen())
            return;
        if (!QApplication::platformName().contains("eglfs") && vid_resize != 1) {
            if (!dpi_scale) {
                const qreal dpr = util::screenOfWidget(renderer)->devicePixelRatio();
                w = util::logicalSizeForPixels(w, dpr);
                h = util::logicalSizeForPixels(h, dpr);
            }
            renderer->setFixedSize(w, h);
        }
    });

    connect(ui->menubar, &QMenuBar::triggered, this, [this] {
        config_save();
        if (QApplication::activeWindow() == this) {
            ui->stackedWidget->setFocusRenderer();
        }
    });

    connect(this, &MainWindow::updateStatusBarPanes, this, &MainWindow::refreshMediaMenu);
    connect(this, &MainWindow::updateStatusBarTip, status.get(), &MachineStatus::updateTip);
    connect(this, &MainWindow::statusBarMessage, status.get(), &MachineStatus::message, Qt::QueuedConnection);

    ui->actionKeyboard_requires_capture->setChecked(kbd_req_capture);
    ui->actionRight_CTRL_is_left_ALT->setChecked(rctrl_is_lalt);
    ui->actionResizable_window->setChecked(vid_resize == 1);
    ui->actionRemember_size_and_position->setChecked(window_remember);
    ui->menuWindow_scale_factor->setEnabled(vid_resize == 0);
    ui->actionHiDPI_scaling->setChecked(dpi_scale);
    ui->actionHide_status_bar->setChecked(hide_status_bar);
    ui->actionHide_tool_bar->setChecked(hide_tool_bar);
    ui->actionShow_non_primary_monitors->setChecked(show_second_monitors);
    ui->actionUpdate_status_bar_icons->setChecked(update_icons);
    ui->actionShow_USB_activity->setChecked(usb_activity);
    ui->actionApply_fullscreen_stretch_mode_when_maximized->setChecked(video_fullscreen_scale_maximized);

#ifdef Q_OS_MACOS
    ui->actionApply_fullscreen_stretch_mode_when_maximized->setVisible(false);
#else
    /* Hard power off is the same as exiting. Only macOS needs it, since Qt
       moves Exit out of the Action menu into the application menu there. */
    ui->actionPower_off->setVisible(false);
#endif

    if ((QApplication::platformName().contains("eglfs") || QApplication::platformName() == "haiku")) {
        if ((vid_api == RENDERER_OPENGL3) || (vid_api == RENDERER_VULKAN))
            fprintf(stderr, "OpenGL renderers are unsupported on %s.\n", QApplication::platformName().toUtf8().data());
        vid_api = RENDERER_SOFTWARE;
        ui->actionVulkan->setVisible(false);
        ui->actionOpenGL->setVisible(false);
    }

#ifndef USE_VNC
    if (vid_api == RENDERER_VNC)
        vid_api = RENDERER_SOFTWARE;
    ui->actionVNC->setVisible(false);
#endif

#if QT_CONFIG(vulkan)
    bool vulkanAvailable = false;
    {
        QVulkanInstance instance;
        instance.setApiVersion(QVersionNumber(1, 0));
        if (instance.create()) {
            uint32_t physicalDevices = 0;
            instance.functions()->vkEnumeratePhysicalDevices(instance.vkInstance(), &physicalDevices, nullptr);
            if (physicalDevices != 0) {
                vulkanAvailable = true;
            }
        }
    }
    if (!vulkanAvailable)
#endif
    {
        if (vid_api == RENDERER_VULKAN)
            vid_api = RENDERER_SOFTWARE;
        ui->actionVulkan->setVisible(false);
    }

    auto actGroup = new QActionGroup(this);
    actGroup->addAction(ui->actionSoftware_Renderer);
    actGroup->addAction(ui->actionOpenGL);
    actGroup->addAction(ui->actionVulkan);
    actGroup->addAction(ui->actionVNC);
    actGroup->setExclusive(true);

    connect(actGroup, &QActionGroup::triggered, [this](QAction *action) {
        vid_api = action->property("vid_api").toInt();
#ifdef USE_VNC
        if (vnc_enabled && vid_api != RENDERER_VNC) {
            startblit();
            vnc_enabled = 0;
            vnc_close();
            video_setblit(qt_blit);
            endblit();
        }
#endif
        RendererStack::Renderer newVidApi = RendererStack::Renderer::Software;
        switch (vid_api) {
            default:
                break;
            case RENDERER_SOFTWARE:
                newVidApi = RendererStack::Renderer::Software;
                break;
            case RENDERER_OPENGL3:
                newVidApi = RendererStack::Renderer::OpenGL3;
                break;
            case RENDERER_VULKAN:
                newVidApi = RendererStack::Renderer::Vulkan;
                break;
#ifdef USE_VNC
            case RENDERER_VNC:
                {
                    newVidApi = RendererStack::Renderer::Software;
                    startblit();
                    vnc_enabled = vnc_init(nullptr);
                    endblit();
                }
#endif
        }
        if (vid_api == RENDERER_VNC)
            setMainWindowMonitor(0);
        updateMainMonitorMenu();
        updateSecondaryMonitorsMenu();
        ui->stackedWidget->switchRenderer(newVidApi);
        ui->menuOpenGL_input_scale->setEnabled(newVidApi == RendererStack::Renderer::OpenGL3);
        ui->menuOpenGL_input_stretch_mode->setEnabled(newVidApi == RendererStack::Renderer::OpenGL3);
        for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
            if (renderers[i] && renderers[i]->wantsWindowShown())
                renderers[i]->switchRenderer(newVidApi);
        }
    });

    connect(ui->stackedWidget, &RendererStack::rendererOptionsChanged, this, [this]() {
        ui->actionRenderer_options->setEnabled(ui->stackedWidget->hasOptions());
    });
    recordingActions = Recording::install(this, ui->menuTools);
    videoOutput = std::make_unique<VideoOutputRouter>(this, ui->menuView);
    connect(ui->stackedWidget, &RendererStack::rendererSwitching, this, [this] {
        if (videoOutput)
            videoOutput->setRenderer(RendererStack::Renderer::None);
    });
    connect(ui->stackedWidget, &RendererStack::rendererChanged, [this]() {
        ui->actionRenderer_options->setEnabled(ui->stackedWidget->hasOptions());
        repaintPausedMonitor(ui->stackedWidget);
        if (videoOutput)
            videoOutput->setRenderer(ui->stackedWidget->activeRenderer());
    });

    /* Trigger initial renderer switch */
    for (const auto action : actGroup->actions())
        if (action->property("vid_api").toInt() == vid_api) {
            action->setChecked(true);
            emit actGroup->triggered(action);
            break;
        }

    ui->action_0_5x_2->setChecked(video_gl_input_scale < 1.0);
    ui->action_1x_2->setChecked(video_gl_input_scale >= 1.0 && video_gl_input_scale < 1.5);
    ui->action1_5x_2->setChecked(video_gl_input_scale >= 1.5 && video_gl_input_scale < 2.0);
    ui->action_2x_2->setChecked(video_gl_input_scale >= 2.0 && video_gl_input_scale < 3.0);
    ui->action_3x_2->setChecked(video_gl_input_scale >= 3.0 && video_gl_input_scale < 4.0);
    ui->action_4x_2->setChecked(video_gl_input_scale >= 4.0 && video_gl_input_scale < 5.0);
    ui->action_5x_2->setChecked(video_gl_input_scale >= 5.0 && video_gl_input_scale < 6.0);
    ui->action_6x_2->setChecked(video_gl_input_scale >= 6.0 && video_gl_input_scale < 7.0);
    ui->action_7x_2->setChecked(video_gl_input_scale >= 7.0 && video_gl_input_scale < 8.0);
    ui->action_8x_2->setChecked(video_gl_input_scale >= 8.0);

    actGroup = new QActionGroup(this);
    actGroup->addAction(ui->action_0_5x_2);
    actGroup->addAction(ui->action_1x_2);
    actGroup->addAction(ui->action1_5x_2);
    actGroup->addAction(ui->action_2x_2);
    actGroup->addAction(ui->action_3x_2);
    actGroup->addAction(ui->action_4x_2);
    actGroup->addAction(ui->action_5x_2);
    actGroup->addAction(ui->action_6x_2);
    actGroup->addAction(ui->action_7x_2);
    actGroup->addAction(ui->action_8x_2);
    connect(actGroup, &QActionGroup::triggered, this, [this](QAction *action) {
        if (action == ui->action_0_5x_2)
            video_gl_input_scale = 0.5;
        if (action == ui->action_1x_2)
            video_gl_input_scale = 1;
        if (action == ui->action1_5x_2)
            video_gl_input_scale = 1.5;
        if (action == ui->action_2x_2)
            video_gl_input_scale = 2;
        if (action == ui->action_3x_2)
            video_gl_input_scale = 3;
        if (action == ui->action_4x_2)
            video_gl_input_scale = 4;
        if (action == ui->action_5x_2)
            video_gl_input_scale = 5;
        if (action == ui->action_6x_2)
            video_gl_input_scale = 6;
        if (action == ui->action_7x_2)
            video_gl_input_scale = 7;
        if (action == ui->action_8x_2)
            video_gl_input_scale = 8;
    });

    switch (scale) {
        default:
            break;
        case 0:
            ui->action0_5x->setChecked(true);
            break;
        case 1:
            ui->action1x->setChecked(true);
            break;
        case 2:
            ui->action1_5x->setChecked(true);
            break;
        case 3:
            ui->action2x->setChecked(true);
            break;
        case 4:
            ui->action3x->setChecked(true);
            break;
        case 5:
            ui->action4x->setChecked(true);
            break;
        case 6:
            ui->action5x->setChecked(true);
            break;
        case 7:
            ui->action6x->setChecked(true);
            break;
        case 8:
            ui->action7x->setChecked(true);
            break;
        case 9:
            ui->action8x->setChecked(true);
            break;
    }
    actGroup = new QActionGroup(this);
    actGroup->addAction(ui->action0_5x);
    actGroup->addAction(ui->action1x);
    actGroup->addAction(ui->action1_5x);
    actGroup->addAction(ui->action2x);
    actGroup->addAction(ui->action3x);
    actGroup->addAction(ui->action4x);
    actGroup->addAction(ui->action5x);
    actGroup->addAction(ui->action6x);
    actGroup->addAction(ui->action7x);
    actGroup->addAction(ui->action8x);
    switch (video_filter_method) {
        default:
            break;
        case 0:
            ui->actionNearest->setChecked(true);
            break;
        case 1:
            ui->actionLinear->setChecked(true);
            break;
    }
    actGroup = new QActionGroup(this);
    actGroup->addAction(ui->actionNearest);
    actGroup->addAction(ui->actionLinear);
    switch (video_fullscreen_scale) {
        default:
            break;
        case FULLSCR_SCALE_FULL:
            ui->actionFullScreen_stretch->setChecked(true);
            break;
        case FULLSCR_SCALE_43:
            ui->actionFullScreen_43->setChecked(true);
            break;
        case FULLSCR_SCALE_KEEPRATIO:
            ui->actionFullScreen_keepRatio->setChecked(true);
            break;
        case FULLSCR_SCALE_INT:
            ui->actionFullScreen_int->setChecked(true);
            break;
        case FULLSCR_SCALE_INT43:
            ui->actionFullScreen_int43->setChecked(true);
            break;
        case FULLSCR_SCALE_CENTER:
            ui->actionFullScreen_center->setChecked(true);
            break;
        case FULLSCR_SCALE_CENTER43:
            ui->actionFullScreen_center43->setChecked(true);
            break;
        case FULLSCR_SCALE_INT43_VERT:
            ui->actionFullScreen_int43_vert->setChecked(true);
            break;
    }

    actGroup = new QActionGroup(this);
    actGroup->addAction(ui->actionMouse);
    actGroup->addAction(ui->actionTablet);
    actGroup->addAction(ui->actionTablet_Crosshair);
    actGroup->setExclusive(true);

    connect(actGroup, &QActionGroup::triggered, this, [this](QAction *action) {
        if (action == ui->actionMouse)
            mouse_input_mode = 0;
        if (action == ui->actionTablet)
            mouse_input_mode = 1;
        if (action == ui->actionTablet_Crosshair)
            mouse_input_mode = 2;
        qt_update_tablet_cursor();
    });

    auto orig_mouse_input_mode_initial = mouse_input_mode_initial;

    if (orig_mouse_input_mode_initial == 0)
        ui->actionMouse->setChecked(1);
    if (orig_mouse_input_mode_initial == 1)
        ui->actionTablet->setChecked(1);
    if (orig_mouse_input_mode_initial == 2)
        ui->actionTablet_Crosshair->setChecked(1);

    mouse_input_mode_initial = orig_mouse_input_mode_initial;

    actGroup = new QActionGroup(this);
    actGroup->addAction(ui->actionFullScreen_stretch);
    actGroup->addAction(ui->actionFullScreen_43);
    actGroup->addAction(ui->actionFullScreen_keepRatio);
    actGroup->addAction(ui->actionFullScreen_int);
    actGroup->addAction(ui->actionFullScreen_int43);
    actGroup->addAction(ui->actionFullScreen_center);
    actGroup->addAction(ui->actionFullScreen_center43);
    actGroup->addAction(ui->actionFullScreen_int43_vert);
    switch (video_gl_input_scale_mode) {
        default:
            break;
        case FULLSCR_SCALE_FULL:
            ui->action_Full_screen_stretch_gl->setChecked(true);
            break;
        case FULLSCR_SCALE_43:
            ui->action_4_3_gl->setChecked(true);
            break;
        case FULLSCR_SCALE_KEEPRATIO:
            ui->action_Square_pixels_keep_ratio_gl->setChecked(true);
            break;
        case FULLSCR_SCALE_INT:
            ui->action_Integer_scale_gl->setChecked(true);
            break;
        case FULLSCR_SCALE_INT43:
            ui->action4_3_Integer_scale_gl->setChecked(true);
            break;
    }
    actGroup = new QActionGroup(this);
    actGroup->addAction(ui->action_Full_screen_stretch_gl);
    actGroup->addAction(ui->action_4_3_gl);
    actGroup->addAction(ui->action_Square_pixels_keep_ratio_gl);
    actGroup->addAction(ui->action_Integer_scale_gl);
    actGroup->addAction(ui->action4_3_Integer_scale_gl);
    connect(actGroup, &QActionGroup::triggered, this, [this](QAction *action) {
        if (action == ui->action_Full_screen_stretch_gl)
            video_gl_input_scale_mode = FULLSCR_SCALE_FULL;
        if (action == ui->action_4_3_gl)
            video_gl_input_scale_mode = FULLSCR_SCALE_43;
        if (action == ui->action_Square_pixels_keep_ratio_gl)
            video_gl_input_scale_mode = FULLSCR_SCALE_KEEPRATIO;
        if (action == ui->action_Integer_scale_gl)
            video_gl_input_scale_mode = FULLSCR_SCALE_INT;
        if (action == ui->action4_3_Integer_scale_gl)
            video_gl_input_scale_mode = FULLSCR_SCALE_INT43;
    });
    refreshDisplayRatioActions();
    if (force_constant_mouse > 0) {
        ui->actionUpdate_mouse_every_CPU_frame->setChecked(true);
    }

    if (!vnc_enabled)
        video_setblit(qt_blit);

    if (start_in_fullscreen) {
        connect(ui->stackedWidget, &RendererStack::blitToRenderer, this, [this]() {
            if (start_in_fullscreen) {
                QTimer::singleShot(100, ui->actionFullscreen, &QAction::trigger);
                start_in_fullscreen = 0;
            }
        });
    }

#ifdef MTR_ENABLED
    {
        ui->actionBegin_trace->setVisible(true);
        ui->actionEnd_trace->setVisible(true);
        ui->actionBegin_trace->setShortcut(QKeySequence(Qt::Key_Control + Qt::Key_T));
        ui->actionEnd_trace->setShortcut(QKeySequence(Qt::Key_Control + Qt::Key_T));
        ui->actionEnd_trace->setDisabled(true);
        static auto init_trace = [&] {
            mtr_init("trace.json");
            mtr_start();
        };
        static auto shutdown_trace = [&] {
            mtr_stop();
            mtr_shutdown();
        };
        static bool trace = false;
        connect(ui->actionBegin_trace, &QAction::triggered, this, [this] {
            if (trace)
                return;
            ui->actionBegin_trace->setDisabled(true);
            ui->actionEnd_trace->setDisabled(false);
            init_trace();
            trace = true;
        });
        connect(ui->actionEnd_trace, &QAction::triggered, this, [this] {
            if (!trace)
                return;
            ui->actionBegin_trace->setDisabled(false);
            ui->actionEnd_trace->setDisabled(true);
            shutdown_trace();
            trace = false;
        });
    }
#endif

    setContextMenuPolicy(Qt::PreventContextMenu);

    qRegisterMetaType<monitor_t *>("monitor_t *");
    connect(this, &MainWindow::initRendererMonitor, this, &MainWindow::initRendererMonitorSlot);
    connect(this, &MainWindow::initRendererMonitorForNonQtThread, this, &MainWindow::initRendererMonitorSlot, Qt::BlockingQueuedConnection);
    connect(this, &MainWindow::destroyRendererMonitor, this, &MainWindow::destroyRendererMonitorSlot);
    connect(this, &MainWindow::destroyRendererMonitorForNonQtThread, this, &MainWindow::destroyRendererMonitorSlot, Qt::BlockingQueuedConnection);

#ifdef Q_OS_MACOS
    QTimer::singleShot(0, this, [this]() {
        for (auto curObj : this->menuBar()->children()) {
            if (qobject_cast<QMenu *>(curObj)) {
                auto menu = qobject_cast<QMenu *>(curObj);
                menu->setSeparatorsCollapsible(false);
                for (auto curObj2 : menu->children()) {
                    if (qobject_cast<QMenu *>(curObj2)) {
                        auto menu2 = qobject_cast<QMenu *>(curObj2);
                        menu2->setSeparatorsCollapsible(false);
                    }
                }
            }
        }
    });
#endif

    QTimer::singleShot(0, this, [this]() {
        for (auto curObj : this->menuBar()->children()) {
            if (qobject_cast<QMenu *>(curObj)) {
                auto menu = qobject_cast<QMenu *>(curObj);
                for (auto curObj2 : menu->children()) {
                    if (qobject_cast<QAction *>(curObj2)) {
                        auto action = qobject_cast<QAction *>(curObj2);
                        if (!action->shortcut().isEmpty()) {
                            this->insertAction(nullptr, action);
                        }
                    }
                }
            }
        }
    });

    actGroup = new QActionGroup(this);
    actGroup->addAction(ui->actionCursor_Puck);
    actGroup->addAction(ui->actionPen);

    if (tablet_tool_type == 1) {
        ui->actionPen->setChecked(true);
    } else {
        ui->actionCursor_Puck->setChecked(true);
    }

#ifdef XKBCOMMON
#    ifdef XKBCOMMON_X11
    if (QApplication::platformName().contains("xcb"))
        xkbcommon_x11_init();
    else
#    endif
#    ifdef WAYLAND
        if (QApplication::platformName().contains("wayland"))
        xkbcommon_wl_init();
    else
#    endif
    {
    }
#endif

#if defined Q_OS_UNIX && !defined Q_OS_MACOS && !defined Q_OS_HAIKU
    if (QApplication::platformName().contains("xcb")) {
        QTimer::singleShot(0, this, [this] {
            auto whandle = windowHandle();
            if (!whandle) {
                qWarning() << "No window handle";
            } else {
                QPlatformWindow *window = whandle->handle();
                set_wm_class(window->winId(), vm_name);
            }
        });
    }
#endif

    updateShortcuts();
}

void
MainWindow::closeEvent(QCloseEvent *event)
{
    if (!exiting_manually && mouse_capture) {
        event->ignore();
        return;
    }
    exiting_manually = 0;

    const bool skip_confirmation = skip_exit_confirmation;
    skip_exit_confirmation       = false;

    if (!skip_confirmation && confirm_exit && confirm_exit_cmdl && cpu_thread_run) {
        QMessageBox questionbox(QMessageBox::Icon::Question, "86Box", tr("Are you sure you want to exit 86Box?"), QMessageBox::Yes | QMessageBox::No, this);
        auto        chkbox = new QCheckBox(tr("Don't show this message again"));
        questionbox.setCheckBox(chkbox);
        chkbox->setChecked(!confirm_exit);

        QObject::connect(chkbox, &QCheckBox::CHECK_STATE_CHANGED, [](int state) {
            confirm_exit = (state == Qt::CheckState::Unchecked);
        });
        questionbox.exec();
        if (questionbox.result() == QMessageBox::No) {
            confirm_exit = true;
            event->ignore();
            return;
        }
        if (!confirm_exit)
            config_save_global_setting("Emulator", "confirm_exit");
    }
    if (window_remember && !video_fullscreen) {
        window_w = ui->stackedWidget->width();
        window_h = ui->stackedWidget->height();
        if (!QApplication::platformName().contains("wayland")) {
            window_x = this->geometry().x();
            window_y = this->geometry().y();
        }
        for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
            if (renderers[i]) {
                auto &settings = *renderers[i]->windowSettings();
                settings.mon_window_w = renderers[i]->windowedGeometry().width();
                settings.mon_window_h = renderers[i]->windowedGeometry().height();
                if (QApplication::platformName().contains("wayland"))
                    continue;
                settings.mon_window_x = renderers[i]->windowedGeometry().x();
                settings.mon_window_y = renderers[i]->windowedGeometry().y();
            }
        }
    }

    if (ui->stackedWidget->mouse_exit_func)
        ui->stackedWidget->mouse_exit_func();

    if (mouse_capture)
        emit setMouseCapture(false);

    /* Tear down every hardware renderer while the event loop still runs;
       the windows themselves are destroyed by pc_close() after it ends.
       Visible secondary windows need this as much as hidden ones. */
    ui->stackedWidget->switchRenderer(RendererStack::Renderer::Software);
    for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
        if (!renderers[i])
            continue;
        if (renderers[i]->isHidden())
            renderers[i]->show();
        renderers[i]->switchRenderer(RendererStack::Renderer::Software);
    }

    /* Keep "visible" as it is now: the window closing with the main window
       must not count as the user closing it. */
    if (midiLcd) {
        disconnect(midiLcd, nullptr, this, nullptr);
        midiLcd->saveSettings();
        config_save();
    }
    if (softKeyboard) {
        disconnect(softKeyboard, nullptr, this, nullptr);
        softKeyboard->saveSettings();
        softKeyboard->releaseAllKeys();
        config_save();
    }

    qt_nvr_save();
    runctl_request_stop();
    event->accept();
}

void
ui_update_force_interpreter()
{
    emit main_window->forceInterpretationCompleted();
}

void
MainWindow::updateShortcuts()
{
    /*
     Update menu shortcuts from accelerator table

     Note that these only work in windowed mode. If you add any new shortcuts,
     you have to go duplicate them in MainWindow::eventFilter()
     */

    // First we need to wipe all existing accelerators, otherwise Qt will
    // run into conflicts with old ones.
    ui->actionTake_screenshot->setShortcut(QKeySequence());
    ui->actionTake_raw_screenshot->setShortcut(QKeySequence());
    ui->actionCopy_screenshot->setShortcut(QKeySequence());
    ui->actionCopy_raw_screenshot->setShortcut(QKeySequence());
    ui->actionCtrl_Alt_Del->setShortcut(QKeySequence());
    ui->actionCtrl_Alt_Esc->setShortcut(QKeySequence());
    ui->actionNon_maskable_interrupt->setShortcut(QKeySequence());
    ui->actionHard_Reset->setShortcut(QKeySequence());
    ui->actionFast_forward->setShortcut(QKeySequence());
    ui->actionFullscreen->setShortcut(QKeySequence());
    ui->actionPause->setShortcut(QKeySequence());
    ui->actionMute_Unmute->setShortcut(QKeySequence());
    ui->actionForce_interpretation->setShortcut(QKeySequence());
    ui->actionToggle_OSD->setShortcut(QKeySequence());
    ui->actionExit->setShortcut(QKeySequence());
    for (auto *action : recordingActions)
        action->setShortcut(QKeySequence());
    for (auto *action : recordingActions)
        action->setShortcut(FindAcceleratorSeq(action->objectName().toLatin1().constData()));

    int          accID;
    QKeySequence seq;

    accID = FindAccelerator("screenshot");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionTake_screenshot->setShortcut(seq);

    accID = FindAccelerator("raw_screenshot");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionTake_raw_screenshot->setShortcut(seq);

    accID = FindAccelerator("copy_screenshot");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionCopy_screenshot->setShortcut(seq);

    accID = FindAccelerator("copy_raw_screenshot");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionCopy_raw_screenshot->setShortcut(seq);

    accID = FindAccelerator("send_ctrl_alt_del");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionCtrl_Alt_Del->setShortcut(seq);

    accID = FindAccelerator("send_ctrl_alt_esc");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionCtrl_Alt_Esc->setShortcut(seq);

    accID = FindAccelerator("nmi");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionNon_maskable_interrupt->setShortcut(seq);

    accID = FindAccelerator("hard_reset");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionHard_Reset->setShortcut(seq);

    accID = FindAccelerator("fast_forward");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionFast_forward->setShortcut(seq);

    accID = FindAccelerator("fullscreen");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionFullscreen->setShortcut(seq);

    accID = FindAccelerator("pause");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionPause->setShortcut(seq);

    accID = FindAccelerator("mute");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionMute_Unmute->setShortcut(seq);

    accID = FindAccelerator("force_interpretation");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionForce_interpretation->setShortcut(seq);

    accID = FindAccelerator("toggle_osd");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionToggle_OSD->setShortcut(seq);

    accID = FindAccelerator("exit");
    seq   = QKeySequence::fromString(acc_keys[accID].seq);
    ui->actionExit->setShortcut(seq);
}

void
MainWindow::updateMouseStrings()
{
    const int     release_buttons = mouse_get_release_buttons();
    const QString seq             = QKeySequence(acc_keys[FindAccelerator("release_mouse")].seq, QKeySequence::PortableText).toString(QKeySequence::NativeText);

    if (release_buttons & MOUSE_RELEASE_MIDDLE)
        mouseStringCaptured = tr("Press %1 or middle button to release mouse").arg(seq);
    else if (release_buttons & MOUSE_RELEASE_THUMB)
        mouseStringCaptured = tr("Press %1 or side button to release mouse").arg(seq);
    else
        mouseStringCaptured = tr("Press %1 to release mouse").arg(seq);

    mouseStringUncaptured = tr("Click to capture mouse");
    inputStringCaptured   = tr("Press %1 to release input").arg(seq);
    inputStringUncaptured = tr("Click to capture input");
}

void
MainWindow::resizeEvent(QResizeEvent *event)
{
#ifdef MOVE_WINDOW
    // qDebug() << pos().x() + event->size().width();
    // qDebug() << pos().y() + event->size().height();
    if (vid_resize == 1 || video_fullscreen)
        return;

    int newX = pos().x();
    int newY = pos().y();

    if (((frameGeometry().x() + event->size().width() + 1) > util::screenOfWidget(this)->availableGeometry().right())) {
        // move(util::screenOfWidget(this)->availableGeometry().right() - size().width() - 1, pos().y());
        newX = util::screenOfWidget(this)->availableGeometry().right() - frameGeometry().width() - 1;
        if (newX < 1)
            newX = 1;
    }

    if (((frameGeometry().y() + event->size().height() + 1) > util::screenOfWidget(this)->availableGeometry().bottom())) {
        newY = util::screenOfWidget(this)->availableGeometry().bottom() - frameGeometry().height() - 1;
        if (newY < 1)
            newY = 1;
    }
    move(newX, newY);
#endif /*MOVE_WINDOW*/

    toolbar_label->setText(toolbar_label->fontMetrics().elidedText(toolbar_text, Qt::ElideRight, toolbar_label->width()));
}

void
MainWindow::updateMainMonitorMenu()
{
    auto *menu = ui->menuMain_monitor;
    menu->clear();
    auto *monitor = ui->stackedWidget->monitor();
    if (!monitor) {
        menu->setEnabled(false);
        return;
    }

    const int selected = video_monitor_id(monitor);
    for (int id = 0; id < static_cast<int>(renderers.size()); id++) {
        if (id != 0 && !renderers[id])
            continue;
        const auto *named  = video_monitor_by_id(id);
        auto       *action = menu->addAction(named ? RendererStack::monitorName(named) : tr("Monitor #%1").arg(id + 1));
        action->setData(id);
        action->setCheckable(true);
        mainMonitorActions->addAction(action);
        action->setChecked(id == selected);
    }
    menu->setEnabled(menu->actions().size() > 1 && !vnc_enabled);
}

void
MainWindow::updateSecondaryInput(RendererStack *renderer)
{
    const bool acceptsInput = renderer->acceptsGuestInput();
    if (acceptsInput) {
        renderer->addActions(actions());
    } else {
        for (auto *action : actions())
            renderer->removeAction(action);
    }
    renderer->setWindowFlag(Qt::WindowDoesNotAcceptFocus, !acceptsInput);
    renderer->setFocusPolicy(acceptsInput ? Qt::StrongFocus : Qt::NoFocus);
}

void
MainWindow::repaintPausedMonitor(RendererStack *renderer)
{
    if (dopause && !is_quit && renderer->monitor() && startblit_timeout(1)) {
        video_reblit_monitor(renderer->monitor());
        endblit();
    }
}

void
MainWindow::setMainWindowMonitor(int id, int closingId)
{
    auto *mainRenderer = ui->stackedWidget;
    auto *previous = mainRenderer->monitor();
    if (!previous || id < 0 || id >= static_cast<int>(renderers.size()) ||
        (id != 0 && !renderers[id]))
        return;

    const int previousId = video_monitor_id(previous);
    if (id == previousId)
        return;

    auto *previousWindow = previousId == 0 ? nullptr : renderers[previousId].get();
    auto *selectedWindow = id == 0 ? nullptr : renderers[id].get();
    auto *selected = selectedWindow ? selectedWindow->monitor() : video_primary_monitor;
    if (!selected)
        return;
    const auto rendererType = vid_api == RENDERER_VNC ? RendererStack::Renderer::Software
                                                     : static_cast<RendererStack::Renderer>(vid_api);

    if (mouse_capture)
        plat_mouse_capture(0);

    {
        const std::lock_guard lock(monitorRoutingMutex);
        const auto bind = [](RendererStack *window, monitor_t *monitor) {
            window->bindMonitor(monitor);
            if (monitor)
                monitor->ui_data = window;
        };

        if (previousWindow) {
            previous->ui_data = nullptr;
            bind(previousWindow, previousId == closingId ? nullptr : previous);
        }
        if (selectedWindow)
            bind(selectedWindow, video_primary_monitor);
        bind(mainRenderer, selected);
    }

    /* Shutting down (pc_close() destroying the monitor shown here, after the
       event loop has ended): the windows are only rebound so that none refers
       to a freed monitor. Do not bring renderers back up or show windows. */
    if (is_quit) {
        for (auto *action : mainMonitorActions->actions())
            action->setChecked(action->data().toInt() == id);
        return;
    }

    for (auto *window : { previousWindow, selectedWindow }) {
        if (!window || !window->monitor())
            continue;
        updateSecondaryInput(window);
        if (!video_fullscreen)
            plat_resize_request(window->monitor()->mon_scrnsz_x, window->monitor()->mon_scrnsz_y, window->monitor());
        if (window->wantsWindowShown())
            window->switchRenderer(rendererType);
    }
    for (auto *action : mainMonitorActions->actions())
        action->setChecked(action->data().toInt() == id);
    refreshDisplayRatioActions();
    if (!video_fullscreen)
        plat_resize_request(selected->mon_scrnsz_x, selected->mon_scrnsz_y, selected);
    mainRenderer->switchRenderer(rendererType);

    for (auto *window : { previousWindow, selectedWindow }) {
        if (window && window->monitor() && window->wantsWindowShown())
            window->show();
    }
    /* The windows now show other monitors, so other host screens. */
    if (video_fullscreen)
        updateSecondaryFullscreen();
}

void
MainWindow::initRendererMonitorSlot(monitor_t *monitor)
{
    const int monitor_index = video_monitor_id(monitor);
    if (monitor_index >= static_cast<int>(renderers.size()))
        renderers.resize(monitor_index + 1);

    auto &secondaryRenderer = renderers[monitor_index];
    secondaryRenderer = std::make_unique<RendererStack>(nullptr, monitor);
    auto &settings = *secondaryRenderer->windowSettings();
    monitor->ui_data = secondaryRenderer.get();
    videoOutput->setMonitorPresent(monitor_index, true);
    if (secondaryRenderer) {
        auto *renderer = secondaryRenderer.get();
        connect(renderer, &RendererStack::rendererChanged, this, [this, renderer] {
            if (renderer->wantsWindowShown()) {
                renderer->show();
                repaintPausedMonitor(renderer);
            }
        });
        secondaryRenderer->setWindowFlags(Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
        /* Without a maximize button, Windows maximizes the window over the taskbar. */
        secondaryRenderer->setWindowFlag(Qt::WindowMaximizeButtonHint, vid_resize == 1);
        secondaryRenderer->updateWindowTitle();
        secondaryRenderer->setContextMenuPolicy(Qt::PreventContextMenu);

        updateSecondaryInput(secondaryRenderer.get());

        if (vid_resize == 2)
            secondaryRenderer->setFixedSize(fixed_size_x, fixed_size_y);
        secondaryRenderer->setWindowIcon(this->windowIcon());
#ifdef Q_OS_WINDOWS
        util::setWin11RoundedCorners(secondaryRenderer->winId(), false);
#endif
        if (secondaryRenderer->wantsWindowShown()) {
            secondaryRenderer->show();
            /* A display seen for the first time under its name has no size yet. */
            if (window_remember && (settings.mon_window_w > 0) && (settings.mon_window_h > 0)) {
                secondaryRenderer->setGeometry(settings.mon_window_x < 120 ? 120 : settings.mon_window_x,
                                               settings.mon_window_y < 120 ? 120 : settings.mon_window_y,
                                               settings.mon_window_w > 2048 ? 2048 : settings.mon_window_w,
                                               settings.mon_window_h > 2048 ? 2048 : settings.mon_window_h);
            }
            if (settings.mon_window_maximized)
                secondaryRenderer->showMaximized();
            secondaryRenderer->switchRenderer((RendererStack::Renderer) vid_api);
            secondaryRenderer->setMouseTracking(true);

            if (settings.mon_window_maximized) {
                if (renderers[monitor_index])
                    renderers[monitor_index]->onResize(renderers[monitor_index]->width(),
                                                       renderers[monitor_index]->height());

                device_force_redraw();
            }
        }
    }
    updateMainMonitorMenu();
    updateSecondaryMonitorsMenu();
    if (video_fullscreen)
        QTimer::singleShot(0, this, &MainWindow::updateSecondaryFullscreen);
}

void
MainWindow::destroyRendererMonitorSlot(int monitor_index)
{
    videoOutput->setMonitorPresent(monitor_index, false);
    if (monitor_index == 0) {
        const std::lock_guard lock(monitorRoutingMutex);
        if (auto *monitor = ui->stackedWidget->monitor())
            monitor->ui_data = nullptr;
        ui->stackedWidget->stopRenderer();
        return;
    }

    if (auto *monitor = ui->stackedWidget->monitor(); monitor && video_monitor_id(monitor) == monitor_index)
        setMainWindowMonitor(0, monitor_index);

    if (monitor_index < static_cast<int>(renderers.size()) && renderers[monitor_index]) {
        auto &settings = *renderers[monitor_index]->windowSettings();
        if (window_remember) {
            settings.mon_window_w = renderers[monitor_index]->windowedGeometry().width();
            settings.mon_window_h = renderers[monitor_index]->windowedGeometry().height();
            settings.mon_window_x = renderers[monitor_index]->windowedGeometry().x();
            settings.mon_window_y = renderers[monitor_index]->windowedGeometry().y();
        }
        config_save();
        /* Do not leave the pointer captured by a window about to go away. */
        if (mouse_capture && captureRenderer == renderers[monitor_index].get())
            emit setMouseCapture(false);
        {
            const std::lock_guard lock(monitorRoutingMutex);
            auto renderer = std::move(renderers[monitor_index]);
            if (auto *monitor = renderer->monitor())
                monitor->ui_data = nullptr;
            renderer.reset();
        }
        while (renderers.size() > 1 && !renderers.back())
            renderers.pop_back();
        updateMainMonitorMenu();
        updateSecondaryMonitorsMenu();
    }
}

MainWindow::~MainWindow()
{
    Recording::shutdown();
    videoOutput.reset();
    delete ui;
}

void
MainWindow::showEvent(QShowEvent *event)
{
    if (shownonce)
        return;
    shownonce = true;
    if (window_remember) {
        if (window_w == 0)
            window_w = 320;
        if (window_h == 0)
            window_h = 200;
    }

    if (window_remember && !QApplication::platformName().contains("wayland")) {
        setGeometry(window_x, window_y, window_w, window_h + menuBar()->height() + (hide_status_bar ? 0 : statusBar()->height()) + (hide_tool_bar ? 0 : ui->toolBar->height()));
    }
    if (vid_resize == 2) {
        setFixedSize(fixed_size_x, fixed_size_y + menuBar()->height() + (hide_status_bar ? 0 : statusBar()->height()) + (hide_tool_bar ? 0 : ui->toolBar->height()));

        ui->stackedWidget->monitor()->mon_scrnsz_x = fixed_size_x;
        ui->stackedWidget->monitor()->mon_scrnsz_y = fixed_size_y;
    }
    if (window_remember && vid_resize == 1) {
        ui->stackedWidget->setFixedSize(window_w, window_h);
        this->adjustSize();
    }
}

void
MainWindow::updateMenuKeyboardState()
{
#ifndef Q_OS_MACOS
    const bool enabled = dopause || (kbd_req_capture && !mouse_capture);
    if (menu_keyboard_state == enabled)
        return;

    menu_keyboard_state = enabled;
    qt_set_sequence_auto_mnemonic(enabled);
    /* Changing mnemonic generation does not rebuild QMenuBar's shortcut table.
       Refresh it only when visible, without revealing a hidden fullscreen menu. */
    if (ui->menubar->isVisible()) {
        ui->menubar->hide();
        ui->menubar->show();
    }
#endif
}

void
MainWindow::on_actionKeyboard_requires_capture_triggered()
{
    kbd_req_capture ^= 1;
    updateMenuKeyboardState();
}

void
MainWindow::on_actionRight_CTRL_is_left_ALT_triggered()
{
    rctrl_is_lalt ^= 1;
}

bool
MainWindow::confirmHardReset()
{
    if (confirm_reset) {
        QMessageBox questionbox(QMessageBox::Icon::Question, EMU_NAME, tr("Are you sure you want to hard reset the emulated machine?"), QMessageBox::Yes | QMessageBox::No, this);
        const auto  chkbox = new QCheckBox(tr("Don't show this message again"));
        questionbox.setCheckBox(chkbox);
        chkbox->setChecked(!confirm_reset);

        QObject::connect(chkbox, &QCheckBox::CHECK_STATE_CHANGED, [](int state) {
            confirm_reset = (state == Qt::CheckState::Unchecked);
        });
        questionbox.exec();
        if (questionbox.result() == QMessageBox::No) {
            confirm_reset = true;
            return false;
        }
        if (!confirm_reset)
            config_save_global_setting("Emulator", "confirm_reset");
    }
    config_changed = 2;
    return true;
}

void
MainWindow::on_actionHard_Reset_triggered()
{
    if (confirmHardReset())
        pc_reset_hard();
}

/* PC-98 boards with software DIP switches enter their setup menu only when
   HELP is held at power-on, which a host key cannot do through a hard reset. */
void
MainWindow::on_actionHard_reset_into_setup_triggered()
{
    if (confirmHardReset())
        machine_pc98_hard_reset_setup();
}

void
MainWindow::on_actionCtrl_Alt_Del_triggered()
{
    pc_send_cad();
}

void
MainWindow::on_actionCtrl_Alt_Esc_triggered()
{
    pc_send_cae();
}

void
MainWindow::on_actionSend_underscore_triggered()
{
    pc_send_underscore();
}

void
MainWindow::on_actionNon_maskable_interrupt_triggered()
{
    nmi_raise();
}

void
MainWindow::on_actionPause_triggered()
{
    runctl_toggle_pause();
}

void
MainWindow::on_actionToggle_OSD_triggered()
{
    qt_osd_toggle();
}

void
MainWindow::on_actionExit_triggered()
{
    exiting_manually = 1;
    close();
}

void
MainWindow::emitVmmSignal()
{
    emit vmmConfigurationChanged();
}

void
MainWindow::setVmmSupervised(bool supervised)
{
    vmm_supervised = supervised;
}

void
MainWindow::on_actionSettings_triggered()
{
    if (auto *live=findChild<QDialog *>("expansionLive")) live->close();
    runctl_sync_pause();
    Settings settings(this);
    settings.showManagerProperty(managerTarget, managerRow);
    settings.setModal(true);
    settings.setWindowModality(Qt::WindowModal);
    settings.setWindowFlag(Qt::CustomizeWindowHint, true);
    settings.setWindowFlag(Qt::WindowTitleHint, true);
    settings.setWindowFlag(Qt::WindowSystemMenuHint, false);
    settings.exec();

    switch (settings.result()) {
        default:
            break;
        case QDialog::Accepted:
            settings.save(0);
#ifdef PHYSICAL_STORAGE
            storage_physics_restart_fans_on_reset();
#endif
            config_changed = 2;
            emit vmmConfigurationChanged();
            video_copy = (video_grayscale || invert_display) ? video_transform_copy : memcpy;
            config_save();
            // The front power button already requests a cold start.
            if (runctl_pause_reasons() & RUN_PAUSE_POWER)
                break;
            pc_reset_hard();
            reset_screen_size();
            device_force_redraw();
            video_monitor_for_each([](monitor_t *monitor, void *) { video_force_resize_set_monitor(1, monitor); }, nullptr);
            break;
        case QDialog::Rejected:
            break;
    }
    runctl_sync_resume();
}

void
MainWindow::processKeyboardInput(bool down, uint32_t keycode)
{
#if defined(Q_OS_WINDOWS) /* non-raw input */
    keycode &= 0xffff;
#elif defined(Q_OS_MACOS)
    keycode = (keycode < 127) ? cocoa_keycodes[keycode] : 0;
#elif defined(__HAIKU__)
    keycode = be_keycodes[keycode];
#else
#    ifdef XKBCOMMON
    if (xkbcommon_keymap)
        keycode = xkbcommon_translate(keycode);
    else
#    endif
#    ifdef EVDEV_KEYBOARD_HPP
        keycode = evdev_translate(keycode - 8);
#    else
    keycode = 0;
#    endif
#endif

    bool skip = main_window_blocked || (keycode < 0) || (kbd_req_capture && !mouse_capture) || qt_osd_is_visible();

    if (skip)
        return;

    /* The PC-98 has its own serial keyboard and scan-code set. Pass the host
     * scan through unchanged so Print Screen/Pause and keypad keys reach the
     * PC-98 translator instead of the IBM keyboard-sequence emulation below. */
    if (machine_has_bus(machine, MACHINE_PC98) > 0) {
        keyboard_input(down, keycode);
        return;
    }

    /* Apply special cases. */
    switch (keycode) {
        default:
            break;

        case 0x54: /* Alt + Print Screen (special case, i.e. evdev SELECTIVE_SCREENSHOT) */
            /* Send Alt as well. */
            if (down) {
                keyboard_input(down, 0x38);
            } else {
                keyboard_input(down, keycode);
                keycode = 0x38;
            }
            break;

        case 0x80 ... 0xff:   /* regular break codes */
        case 0x10b:           /* Microsoft scroll up normal */
        case 0x180 ... 0x1ff: /* E0 break codes (including Microsoft scroll down normal) */
            /* This key uses a break code as make. Send it manually, only on press. */
            if (down && (mouse_capture || !kbd_req_capture || (video_fullscreen && !fullscreen_ui_visible))) {
                if (keycode & 0x100)
                    keyboard_send(0xe0);
                keyboard_send(keycode & 0xff);
            }
            return;

        case 0x11d: /* Right Ctrl */
            if (rctrl_is_lalt)
                keycode = 0x38; /* map to Left Alt */
            break;

        case 0x137:                                                  /* Print Screen */
            if (keyboard_recv_ui(0x38) || keyboard_recv_ui(0x138)) { /* Alt+ */
                keycode = 0x54;
            } else if (down) {
                keyboard_input(down, 0x12a);
            } else {
                keyboard_input(down, keycode);
                keycode = 0x12a;
            }
            break;

        case 0x145:                                                  /* Pause */
            if (keyboard_recv_ui(0x1d) || keyboard_recv_ui(0x11d)) { /* Ctrl+ */
                keycode = 0x146;
            } else {
                keyboard_input(down, 0xe11d);
                keycode &= 0x00ff;
            }
            break;
    }

    keyboard_input(down, keycode);
}

#ifdef Q_OS_MACOS
// These modifiers are listed as "device-dependent" in IOLLEvent.h, but
// that's followed up with "(really?)". It's the only way to distinguish
// left and right modifiers with Qt 6 on macOS, so let's just roll with it.
static std::unordered_map<uint32_t, uint16_t> mac_modifiers_to_xt = {
    { NX_DEVICELCTLKEYMASK,                0x1D  },
    { NX_DEVICELSHIFTKEYMASK,              0x2A  },
    { NX_DEVICERSHIFTKEYMASK,              0x36  },
    { NX_DEVICELCMDKEYMASK,                0x15B },
    { NX_DEVICERCMDKEYMASK,                0x15C },
    { NX_DEVICELALTKEYMASK,                0x38  },
    { NX_DEVICERALTKEYMASK,                0x138 },
    { NX_DEVICE_ALPHASHIFT_STATELESS_MASK, 0x3A  },
    { NX_DEVICERCTLKEYMASK,                0x11D },
};
static bool mac_iso_swap = false;

void
MainWindow::processMacKeyboardInput(bool down, const QKeyEvent *event)
{
    // Per QTBUG-69608 (https://bugreports.qt.io/browse/QTBUG-69608),
    // QKeyEvents QKeyEvents for presses/releases of modifiers on macOS give
    // nativeVirtualKey() == 0 (at least in Qt 6). Handle this by manually
    // processing the nativeModifiers(). We need to check whether the key() is
    // a known modifier because because kVK_ANSI_A is also 0, so the
    // nativeVirtualKey() == 0 condition is ambiguous...
    if (event->nativeVirtualKey() == 0
        && (event->key() == Qt::Key_Shift
            || event->key() == Qt::Key_Control
            || event->key() == Qt::Key_Meta
            || event->key() == Qt::Key_Alt
            || event->key() == Qt::Key_AltGr
            || event->key() == Qt::Key_CapsLock)) {
        // We only process one modifier at a time since events from Qt seem to
        // always be non-coalesced (NX_NONCOALESCEDMASK is always set).
        uint32_t changed_modifiers = last_modifiers ^ event->nativeModifiers();
        for (auto const &pair : mac_modifiers_to_xt) {
            if (changed_modifiers & pair.first) {
                last_modifiers ^= pair.first;
                keyboard_input(down, pair.second);
                return;
            }
        }

        // Caps Lock seems to be delivered as a single key press event when
        // enabled and a single key release event when disabled, so we can't
        // detect Caps Lock being held down; just send an infinitesimally-long
        // press and release as a compromise.
        //
        // The event also doesn't get delivered if you turn Caps Lock off after
        // turning it on when the window isn't focused. Doing better than this
        // probably requires bypassing Qt input processing.
        //
        // It's possible that other lock keys get delivered in this way, but
        // standard Apple keyboards don't have them, so this is untested.
        if (event->key() == Qt::Key_CapsLock) {
            keyboard_input(1, 0x3a);
            keyboard_input(0, 0x3a);
        }
    } else {
        /* Apple ISO keyboards are notorious for swapping ISO_Section and ANSI_Grave
           on *some* layouts and/or models. While macOS can sort this mess out at
           keymap level, it still provides applications with unfiltered, ambiguous
           keycodes, so we have to disambiguate them by making some bold assumptions
           about the user's keyboard layout based on the OS-provided key mappings. */
        auto nvk = event->nativeVirtualKey();
        if ((nvk == 0x0a) || (nvk == 0x32)) {
            /* Flaws:
               - Layouts with `~ on ISO_Section are partially detected due to a conflict with ANSI
               - Czech and Slovak are not detected as they have <> ANSI_Grave and \| ISO_Section (differing from PC actually)
               - Italian is partially detected due to \| conflicting with Brazilian
               - Romanian third level ANSI_Grave is unknown
               - Russian clusters <>, plusminus and paragraph into a four-level ANSI_Grave, with the aforementioned `~ on ISO_Section */
            auto key = event->key();
            if ((nvk == 0x32) && (                                                                 /* system reports ANSI_Grave for ISO_Section keys: */
                                  (key == Qt::Key_Less) || (key == Qt::Key_Greater) ||             /* Croatian, French, German, Icelandic, Italian, Norwegian, Portuguese, Spanish, Spanish Latin America, Turkish Q */
                                  (key == Qt::Key_Ugrave) ||                                       /* French Canadian */
                                  (key == Qt::Key_Icircumflex) ||                                  /* Romanian */
                                  (key == Qt::Key_Iacute) ||                                       /* Hungarian */
                                  (key == Qt::Key_BracketLeft) || (key == Qt::Key_BracketRight) || /* Russian upper two levels */
                                  (key == Qt::Key_W)                                               /* Turkish F */
                                  ))
                mac_iso_swap = true;
            else if ((nvk == 0x0a) && (                                                              /* system reports ISO_Section for ANSI_Grave keys: */
                                       (key == Qt::Key_paragraph) || (key == Qt::Key_plusminus) ||   /* Arabic, British, Bulgarian, Danish shifted, Dutch, Greek, Hebrew, Hungarian shifted, International English, Norwegian shifted, Portuguese, Russian lower two levels, Swiss unshifted, Swedish unshifted, Turkish F */
                                       (key == Qt::Key_At) || (key == Qt::Key_NumberSign) ||         /* Belgian, French */
                                       (key == Qt::Key_Apostrophe) ||                                /* Brazilian unshifted */
                                       (key == Qt::Key_QuoteDbl) ||                                  /* Brazilian shifted, Turkish Q unshifted */
                                       (key == Qt::Key_QuoteLeft) ||                                 /* Croatian (right quote unknown) */
                                       (key == Qt::Key_Dollar) ||                                    /* Danish unshifted */
                                       (key == Qt::Key_AsciiCircum) || (key == 0x1ffffff) ||         /* German unshifted (0x1ffffff according to one tester), Polish unshifted */
                                       (key == Qt::Key_degree) ||                                    /* German shifted, Icelandic unshifted, Spanish Latin America shifted, Swiss shifted, Swedish shifted */
                                       (key == Qt::Key_0) ||                                         /* Hungarian unshifted */
                                       (key == Qt::Key_diaeresis) ||                                 /* Icelandic shifted */
                                       (key == Qt::Key_acute) ||                                     /* Norwegian unshifted */
                                       (key == Qt::Key_Asterisk) ||                                  /* Polish shifted */
                                       (key == Qt::Key_masculine) || (key == Qt::Key_ordfeminine) || /* Spanish (masculine unconfirmed) */
                                       (key == Qt::Key_Eacute) ||                                    /* Turkish Q shifted */
                                       (key == Qt::Key_Slash)                                        /* French Canadian unshifted, Ukrainian shifted */
                                       ))
                mac_iso_swap = true;
#    if 0
            if (down) {
                QMessageBox questionbox(QMessageBox::Icon::Information, QString("Mac key swap test"), QString("nativeVirtualKey 0x%1\nnativeScanCode 0x%2\nkey 0x%3\nmac_iso_swap %4").arg(nvk, 0, 16).arg(event->nativeScanCode(), 0, 16).arg(key, 0, 16).arg(mac_iso_swap ? "yes" : "no"), QMessageBox::Ok, this);
                questionbox.exec();
            }
#    endif
            if (mac_iso_swap)
                nvk = (nvk == 0x0a) ? 0x32 : 0x0a;
        }
        // Special case for command + forward delete to send insert.
        if ((event->nativeModifiers() & NSEventModifierFlagCommand) && ((event->nativeVirtualKey() == nvk_Delete) || event->key() == Qt::Key_Delete)) {
            nvk = nvk_Insert; // Qt::Key_Help according to event->key()
        }

        processKeyboardInput(down, nvk);
    }
}
#endif

void
MainWindow::on_actionFullscreen_triggered()
{
    if (video_fullscreen > 0) {
        video_fullscreen = 0;
        showNormal();
        ui->menubar->show();
        if (!hide_status_bar)
            ui->statusbar->show();
        if (!hide_tool_bar)
            ui->toolBar->show();
        fullscreen_ui_visible = 0;
        if (vid_resize != 1) {
            emit resizeContents(vid_resize == 2 ? fixed_size_x : ui->stackedWidget->monitor()->mon_scrnsz_x, vid_resize == 2 ? fixed_size_y : ui->stackedWidget->monitor()->mon_scrnsz_y);
        }
        updateSecondaryFullscreen();
    } else {
        if ((mouse_type != MOUSE_TYPE_NONE) || machine_has_mouse())
            emit setMouseCapture(true);
        video_fullscreen = 1;
        pclog("Full screen: %ix%i\n", QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        setFixedSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        ui->menubar->hide();
        ui->statusbar->hide();
        ui->toolBar->hide();
        ui->stackedWidget->setFixedSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        showFullScreen();
        /* After the main window, whose screen the monitor windows must leave free. */
        QTimer::singleShot(0, this, &MainWindow::updateSecondaryFullscreen);
    }
    fs_on_signal  = false;
    fs_off_signal = false;
    ui->stackedWidget->onResize(ui->stackedWidget->width(), ui->stackedWidget->height());
}

QString
MainWindow::getTitle()
{
    return toolbar_label->text();
}

// Helper to find an accelerator key and return it's sequence
// TODO: Is there a more central place to put this?
QKeySequence
MainWindow::FindAcceleratorSeq(const char *name)
{
    int accID = FindAccelerator(name);
    if (accID == -1)
        return QKeySequence();

    return (QKeySequence::fromString(acc_keys[accID].seq));
}

// Check whether a key event triggers an accelerator
bool
MainWindow::keyMatchesAccelerator(const QKeyEvent *ke, const char *name)
{
    const QKeySequence seq = FindAcceleratorSeq(name);

    /* An unbound accelerator never matches. Some key events carry no key code
       (such as the second character from a doubled dead key on Windows), and
       those would otherwise compare equal to every empty sequence. */
    if (seq.isEmpty())
        return false;

    return ((QKeySequence) (ke->key() | (ke->modifiers() & ~Qt::KeypadModifier)) == seq)
        || ((QKeySequence) (ke->key() | ke->modifiers()) == seq);
}

#include <iostream>

bool
MainWindow::eventFilter(QObject *receiver, QEvent *event)
{
    /* Keys typed into the memory viewer are its own, not the guest's. */
    if ((event->type() == QEvent::KeyPress) || (event->type() == QEvent::KeyRelease) || (event->type() == QEvent::ShortcutOverride)) {
        auto *widget = qobject_cast<QWidget *>(receiver);
        if (widget && qobject_cast<MemoryViewer *>(widget->window()))
            return QMainWindow::eventFilter(receiver, event);
    }

    /* Suppress Qt's default Shift-F10 so the combination still
       reaches the guest. */
    if (event->type() == QEvent::ShortcutOverride) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_F10
            && (ke->modifiers() & Qt::ShiftModifier)
            && !(ke->modifiers() & ~Qt::ShiftModifier)) {
            event->accept();
            return true;
        }
    }

    if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
        auto      *ke   = static_cast<QKeyEvent *>(event);
        const bool down = event->type() == QEvent::KeyPress;

        /* While the OSD is open, route all key input to it, except for the
         * toggle accelerator itself so it can still close the overlay. */
        if (qt_osd_is_visible()) {
            const QKeySequence osdSeq = ui->actionToggle_OSD->shortcut();
            if (down && !ke->isAutoRepeat() && !osdSeq.isEmpty()
                && (((QKeySequence) (ke->key() | (ke->modifiers() & ~Qt::KeypadModifier)) == osdSeq)
                    || ((QKeySequence) (ke->key() | ke->modifiers()) == osdSeq))) {
                ui->actionToggle_OSD->trigger();
                event->accept();
                return true;
            }

            if (qt_osd_key(ke->key(), ke->modifiers(), down, ke->isAutoRepeat(), ke->text().toUtf8().data())) {
                event->accept();
                return true;
            }
        }
    }

    // Detect shortcuts when menubar is hidden
    // TODO: Could this be simplified by proxying the event and manually
    // shoving it into the menubar?
    if (event->type() == QEvent::KeyPress) {
        // We check for mouse release even if we aren't fullscreen,
        // because it's not a menu accelerator.
        QKeyEvent *ke = (QKeyEvent *) event;
        if (mouse_capture) {
            if (keyMatchesAccelerator(ke, "release_mouse")) {
                /* Prevent an Alt-based shortcut from looking like a standalone
                 * Alt press to the guest when the held modifiers are released. */
                this->keyReleaseEvent(ke);
                keyboard_all_up();
                plat_mouse_capture(0);
                event->accept();
                return true;
            }
        }

        this->keyPressEvent(ke);

        if (event->type() == QEvent::KeyPress && video_fullscreen != 0) {
            for (auto *action : recordingActions) {
                if (action->isEnabled() && keyMatchesAccelerator(ke, action->objectName().toLatin1().constData())) {
                    if (!ke->isAutoRepeat())
                        action->trigger();
                    return true;
                }
            }
            if (keyMatchesAccelerator(ke, "screenshot")) {
                ui->actionTake_screenshot->trigger();
            }
            if (keyMatchesAccelerator(ke, "raw_screenshot")) {
                ui->actionTake_raw_screenshot->trigger();
            }
            if (keyMatchesAccelerator(ke, "copy_screenshot")) {
                ui->actionCopy_screenshot->trigger();
            }
            if (keyMatchesAccelerator(ke, "copy_raw_screenshot")) {
                ui->actionCopy_raw_screenshot->trigger();
            }
            if (keyMatchesAccelerator(ke, "fullscreen")) {
                ui->actionFullscreen->trigger();
            }
            if (keyMatchesAccelerator(ke, "toggle_osd")) {
                ui->actionToggle_OSD->trigger();
            }
            if (keyMatchesAccelerator(ke, "hard_reset")) {
                ui->actionHard_Reset->trigger();
            }
            if (keyMatchesAccelerator(ke, "fast_forward")) {
                ui->actionFast_forward->trigger();
            }
            if (keyMatchesAccelerator(ke, "send_ctrl_alt_del")) {
                ui->actionCtrl_Alt_Del->trigger();
            }
            if (keyMatchesAccelerator(ke, "send_ctrl_alt_esc")) {
                ui->actionCtrl_Alt_Esc->trigger();
            }
            if (keyMatchesAccelerator(ke, "nmi")) {
                ui->actionNon_maskable_interrupt->trigger();
            }
            if (keyMatchesAccelerator(ke, "pause")) {
                ui->actionPause->trigger();
            }
            if (keyMatchesAccelerator(ke, "mute")) {
                ui->actionMute_Unmute->trigger();
            }
            if (keyMatchesAccelerator(ke, "exit")) {
                ui->actionExit->trigger();
            }
            if (keyMatchesAccelerator(ke, "toggle_ui_fullscreen")) {
                toggleFullscreenUI();
            }

            return true;
        }
    }

    if (!main_window_blocked && !dopause && (!kbd_req_capture || mouse_capture) && isMainWindowOrRendererActive()) {
#if 0
        if (event->type() == QEvent::Shortcut) {
            auto shortcutEvent = (QShortcutEvent *) event;
            if (shortcutEvent->key() == ui->actionExit->shortcut()) {
                event->accept();
                return true;
            }
        }
#endif
        if (event->type() == QEvent::KeyPress) {
            event->accept();

            return true;
        }
        if (event->type() == QEvent::KeyRelease) {
            event->accept();
            this->keyReleaseEvent((QKeyEvent *) event);
            return true;
        }
    }

    if (receiver == this) {
        if (event->type() == QEvent::WindowBlocked) {
            if (qt_osd_is_visible())
                qt_osd_toggle();
            window_blocked     = true;
            mouse_was_captured = (mouse_capture != 0);
            if ((do_auto_dialog_pause > 0) && !isNonPause)
                runctl_pause(RUN_PAUSE_DIALOG);
            if (mouse_was_captured)
                plat_mouse_capture(0);
            releaseKeyboard();
            main_window_blocked = 1;
        } else if (event->type() == QEvent::WindowUnblocked) {
            window_blocked = false;
            runctl_resume(RUN_PAUSE_DIALOG);
            if (mouse_was_captured) {
                plat_mouse_capture(1);
            }
            main_window_blocked = 0;
        } else if (event->type() == QEvent::WindowStateChange) {
            if ((this->isFullScreen() && (video_fullscreen == 0)) || (!this->isFullScreen() && (video_fullscreen == 1)))
                this->on_actionFullscreen_triggered();
        }
    }

    return QMainWindow::eventFilter(receiver, event);
}

void
MainWindow::refreshMediaMenu()
{
    mm->refresh(ui->menuMedia);
    status->setSoundMenu(ui->menuSound);
    status->setDynarecMenu(dynarecMenu);
    status->setPcCardMenu(pcCardMenu);
    status->refresh(ui->statusbar);
    ui->actionBus_devices->setVisible(machine_has_bus(machine, MACHINE_BUS_PCI | MACHINE_BUS_MCA | MACHINE_BUS_EISA));
    ui->actionHard_reset_into_setup->setVisible(machine_pc98_has_setup_menu(machine));
    if (softKeyboard)
        softKeyboard->syncMachine();
    /* The PC-98 has no underscore without the RO key, which most host
       keyboards lack. */
    ui->actionSend_underscore->setVisible(machine_has_bus(machine, MACHINE_PC98) > 0);
    updatePowerOffAction();
    ui_update_force_interpreter();

    num_label->setToolTip(QShortcut::tr("Num Lock"));
    num_label->setVisible(hasLockLeds());
    scroll_label->setToolTip(QShortcut::tr("Scroll Lock"));
    scroll_label->setVisible(machine_has_bus(machine, MACHINE_BUS_PS2_PORTS | MACHINE_BUS_AT_KBD));
    caps_label->setToolTip(QShortcut::tr("Caps Lock"));
    caps_label->setVisible(hasLockLeds());
    kana_label->setToolTip(QShortcut::tr("Kana Lock"));
    kana_label->setVisible(hasKanaLock());

    bool enable_comp_option = false;
    video_monitor_for_each([](monitor_t *monitor, void *priv) {
        if (monitor->mon_composite)
            *static_cast<bool *>(priv) = true;
    }, &enable_comp_option);

    ui->actionCGA_composite_settings->setEnabled(enable_comp_option);
    refreshDisplayRatioActions();
}

/* Num Lock and Caps Lock: any keyboard port, and the PC-98 keyboards whose
   LEDs the host drives (Num Lock there is a guest-set LED, not a key). */
bool
MainWindow::hasLockLeds()
{
    return machine_has_bus(machine, MACHINE_BUS_PS2_PORTS | MACHINE_BUS_AT_KBD) ||
           machine_pc98_has_kbd_leds(machine);
}

/* Only the AX keyboard and the PC-98 keyboard have a Kana Lock key. A machine
   that ships one has the indicator whatever the bus (on PC-98, the boards
   whose keyboard LEDs the host drives), any other machine has it while an AX
   keyboard is selected on a keyboard port. */
bool
MainWindow::hasKanaLock()
{
    if ((machine_get_kbd_device(machine) == &keyboard_ax_device) || machine_pc98_has_kbd_leds(machine))
        return true;

    return machine_has_bus(machine, MACHINE_BUS_PS2_PORTS | MACHINE_BUS_AT_KBD) && (keyboard_type == KEYBOARD_TYPE_AX);
}

/* Labels the soft power off action after the machine's power button: an ACPI
   power button event, or the PC Convertible's suspend. Machines without one
   can only be powered off hard. */
void
MainWindow::updatePowerOffAction()
{
    const int type = machine_power_button_type();
    if (type == POWER_BUTTON_CONVERTIBLE_SUSPEND) {
        ui->actionACPI_Shutdown->setText(tr("Suspen&d"));
        ui->actionACPI_Shutdown->setToolTip(tr("Suspend"));
    } else {
        ui->actionACPI_Shutdown->setText(tr("&ACPI shutdown"));
        ui->actionACPI_Shutdown->setToolTip(tr("ACPI shutdown"));
    }
    ui->actionACPI_Shutdown->setEnabled(type >= 0 && !(runctl_pause_reasons() & RUN_PAUSE_POWER));
}

void
MainWindow::refreshDisplayRatioActions()
{
    ui->actionForce_4_3_display_ratio->setChecked(force_43 > 0);
    ui->actionForce_device_aspect_ratio->setChecked(force_device_aspect > 0);

    const int dev_x = ui->stackedWidget->monitor()->mon_device_aspect_x;
    const int dev_y = ui->stackedWidget->monitor()->mon_device_aspect_y;
    const bool has_device_aspect = dev_x > 0 && dev_y > 0;
    ui->actionForce_device_aspect_ratio->setVisible(has_device_aspect);
    if (has_device_aspect) {
        ui->actionForce_device_aspect_ratio->setText(
            tr("Force &%1:%2 display ratio").arg(dev_x).arg(dev_y));
    }
}

void
MainWindow::showMessage(int flags, const QString &header, const QString &message, bool richText)
{
    if (QThread::currentThread() == this->thread()) {
        if (!cpu_thread_running) {
            showMessageForNonQtThread(flags, header, message, richText, nullptr);
        } else
            showMessage_(flags, header, message, richText);
    } else {
        std::atomic_bool done = false;
        emit             showMessageForNonQtThread(flags, header, message, richText, &done);
        while (!done) {
            QThread::msleep(1);
        }
    }
}

void
MainWindow::showMessage_(int flags, const QString &header, const QString &message, bool richText, std::atomic_bool *done)
{
    if (done) {
        *done = false;
    }

    auto defaultheader = QString();
    if (header.isEmpty()) {
        if (flags & (MBX_ERROR | MBX_FATAL))
            defaultheader = (flags & MBX_FATAL) ? tr("Fatal error") : tr("Error");
        else
            defaultheader = EMU_NAME;
    }
    QMessageBox box(QMessageBox::Information, (defaultheader.isEmpty() ? header : defaultheader), message, QMessageBox::Ok, this);

    if (flags & (MBX_ERROR | MBX_FATAL)) {
        box.setIcon(QMessageBox::Critical);
    } else if (flags & MBX_WARNING) {
        box.setIcon(QMessageBox::Warning);
        //    } else if (flags & MBX_QUESTION) {
        //        box.setIcon(QMessageBox::Question);
    }
    if (richText)
        box.setTextFormat(Qt::TextFormat::RichText);
    box.exec();
    if (done) {
        *done = true;
    }
    if (cpu_thread_run == 0)
        QApplication::exit((flags & MBX_FATAL) ? -1 : 0);
}

void
MainWindow::keyPressEvent(QKeyEvent *event)
{
    if (!isMainWindowOrRendererActive())
        return;
    if (send_keyboard_input) {
#ifdef Q_OS_MACOS
        processMacKeyboardInput(true, event);
#else
        processKeyboardInput(true, event->nativeScanCode());
#endif
    }

    event->accept();
}

RendererStack *
MainWindow::inputRendererForCapture() const
{
    for (size_t i = 1; i < renderers.size(); i++) {
        const auto &renderer = renderers[i];
        if (renderer && renderer->isVisible() && renderer->acceptsGuestInput() && renderer->isActiveWindow())
            return renderer.get();
    }
    return ui->stackedWidget;
}

bool
MainWindow::isMainWindowOrRendererActive() const
{
    if (QMainWindow::isActiveWindow())
        return true;

    if (softKeyboard && softKeyboard->isActiveWindow())
        return true;

    for (const auto &renderer : renderers) {
        if (renderer && renderer->acceptsGuestInput() && renderer->isActiveWindow())
            return true;
    }

    return false;
}

void
MainWindow::blitToWidget(int x, int y, int w, int h, monitor_t *monitor)
{
    const std::shared_lock lock(monitorRoutingMutex);
    Recording::capture(video_monitor_id(monitor), QRect(x, y, w, h), monitor->target_buffer);
    if (videoOutput)
        videoOutput->capture(video_monitor_id(monitor), QRect(x, y, w, h), monitor->target_buffer);
    auto *renderer = static_cast<RendererStack *>(monitor->ui_data);
    if (renderer && (renderer == ui->stackedWidget || renderer->isVisible()))
        renderer->blit(x, y, w, h);
    else
        video_blit_complete_monitor(monitor);
}

void
MainWindow::applyVideoOutputRoutes()
{
    videoOutput->applyRoutes();
}

void
MainWindow::keyReleaseEvent(QKeyEvent *event)
{
    if (!isMainWindowOrRendererActive())
        return;
    if (event->key() == Qt::Key_Pause) {
        if (keyboard_recv_ui(0x38) && keyboard_recv_ui(0x138)) {
            runctl_toggle_pause();
        }
    }

    if (send_keyboard_input && !event->isAutoRepeat()) {
#ifdef Q_OS_MACOS
        processMacKeyboardInput(false, event);
#else
        processKeyboardInput(false, event->nativeScanCode());
#endif
    }
}

QSize
MainWindow::getRenderWidgetSize()
{
    return ui->stackedWidget->size();
}

void
MainWindow::focusInEvent(QFocusEvent *event)
{
    // this->grabKeyboard();
}

void
MainWindow::focusOutEvent(QFocusEvent *event)
{
    // this->releaseKeyboard();
}

void
MainWindow::on_actionResizable_window_triggered(bool checked)
{
    hide();
    if (checked) {
        vid_resize = 1;
        setFixedSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        setWindowFlag(Qt::MSWindowsFixedSizeDialogHint, false);
        setWindowFlag(Qt::WindowMaximizeButtonHint, true);
        setWindowFlag(Qt::WindowFullscreenButtonHint, true);
        for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
            if (renderers[i]) {
                renderers[i]->setWindowFlag(Qt::WindowMaximizeButtonHint, true);
                renderers[i]->setFixedSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
            }
        }
    } else {
        vid_resize = 0;
        setWindowFlag(Qt::WindowFullscreenButtonHint, false);
        setWindowFlag(Qt::WindowMaximizeButtonHint, false);
        setWindowFlag(Qt::MSWindowsFixedSizeDialogHint);
        for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
            if (renderers[i]) {
                renderers[i]->setWindowFlag(Qt::WindowMaximizeButtonHint, false);
                renderers[i]->setWindowFlag(Qt::WindowFullscreenButtonHint, false);
                emit resizeContentsMonitor(renderers[i]->monitor()->mon_scrnsz_x, renderers[i]->monitor()->mon_scrnsz_y, video_monitor_id(renderers[i]->monitor()));
            }
        }
    }
    show();
    ui->menuWindow_scale_factor->setEnabled(!checked);
    emit resizeContents(ui->stackedWidget->monitor()->mon_scrnsz_x, ui->stackedWidget->monitor()->mon_scrnsz_y);
    ui->stackedWidget->switchRenderer((RendererStack::Renderer) vid_api);
    for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
        if (renderers[i] && renderers[i]->wantsWindowShown()) {
            renderers[i]->show();
            renderers[i]->switchRenderer((RendererStack::Renderer) vid_api);
        }
    }
}

static void
video_toggle_option(QAction *action, int *val)
{
    startblit();
    *val ^= 1;
    video_copy = (video_grayscale || invert_display) ? video_transform_copy : memcpy;
    action->setChecked(*val > 0 ? true : false);
    endblit();
    config_save();
    reset_screen_size();
    device_force_redraw();
    video_monitor_for_each([](monitor_t *monitor, void *) { video_force_resize_set_monitor(1, monitor); }, nullptr);
}

void
MainWindow::on_actionForce_interpretation_triggered()
{
    cpu_force_interpreter ^= 1;
    ui_update_force_interpreter();
}

static void
update_scaled_checkboxes(Ui::MainWindow *ui, QAction *selected)
{
    ui->action0_5x->setChecked(ui->action0_5x == selected);
    ui->action1x->setChecked(ui->action1x == selected);
    ui->action1_5x->setChecked(ui->action1_5x == selected);
    ui->action2x->setChecked(ui->action2x == selected);
    ui->action3x->setChecked(ui->action3x == selected);
    ui->action4x->setChecked(ui->action4x == selected);
    ui->action5x->setChecked(ui->action5x == selected);
    ui->action6x->setChecked(ui->action6x == selected);
    ui->action7x->setChecked(ui->action7x == selected);
    ui->action8x->setChecked(ui->action8x == selected);

    reset_screen_size();
    device_force_redraw();
    video_monitor_for_each([](monitor_t *monitor, void *) { video_force_resize_set_monitor(1, monitor); }, nullptr);
    config_save();
}

void
MainWindow::on_action0_5x_triggered()
{
    scale = 0;
    update_scaled_checkboxes(ui, ui->action0_5x);
}

void
MainWindow::on_action1x_triggered()
{
    scale = 1;
    update_scaled_checkboxes(ui, ui->action1x);
}

void
MainWindow::on_action1_5x_triggered()
{
    scale = 2;
    update_scaled_checkboxes(ui, ui->action1_5x);
}

void
MainWindow::on_action2x_triggered()
{
    scale = 3;
    update_scaled_checkboxes(ui, ui->action2x);
}

void
MainWindow::on_action3x_triggered()
{
    scale = 4;
    update_scaled_checkboxes(ui, ui->action3x);
}

void
MainWindow::on_action4x_triggered()
{
    scale = 5;
    update_scaled_checkboxes(ui, ui->action4x);
}

void
MainWindow::on_action5x_triggered()
{
    scale = 6;
    update_scaled_checkboxes(ui, ui->action5x);
}

void
MainWindow::on_action6x_triggered()
{
    scale = 7;
    update_scaled_checkboxes(ui, ui->action6x);
}

void
MainWindow::on_action7x_triggered()
{
    scale = 8;
    update_scaled_checkboxes(ui, ui->action7x);
}

void
MainWindow::on_action8x_triggered()
{
    scale = 9;
    update_scaled_checkboxes(ui, ui->action8x);
}

void
MainWindow::on_actionNearest_triggered()
{
    video_filter_method = 0;
    ui->actionLinear->setChecked(false);
}

void
MainWindow::on_actionLinear_triggered()
{
    video_filter_method = 1;
    ui->actionNearest->setChecked(false);
}

static void
update_fullscreen_scale_checkboxes(Ui::MainWindow *ui, QAction *selected)
{
    ui->actionFullScreen_stretch->setChecked(selected == ui->actionFullScreen_stretch);
    ui->actionFullScreen_43->setChecked(selected == ui->actionFullScreen_43);
    ui->actionFullScreen_keepRatio->setChecked(selected == ui->actionFullScreen_keepRatio);
    ui->actionFullScreen_int->setChecked(selected == ui->actionFullScreen_int);
    ui->actionFullScreen_int43->setChecked(selected == ui->actionFullScreen_int43);
    ui->actionFullScreen_center->setChecked(selected == ui->actionFullScreen_center);
    ui->actionFullScreen_center43->setChecked(selected == ui->actionFullScreen_center43);
    ui->actionFullScreen_int43_vert->setChecked(selected == ui->actionFullScreen_int43_vert);

    {
        auto widget = ui->stackedWidget->currentWidget();
        ui->stackedWidget->onResize(widget->width(), widget->height());
    }

    for (int i = 1; i < static_cast<int>(main_window->renderers.size()); i++) {
        if (main_window->renderers[i])
            main_window->renderers[i]->onResize(main_window->renderers[i]->width(),
                                                main_window->renderers[i]->height());
    }

    device_force_redraw();
    config_save();
}

void
MainWindow::on_actionFullScreen_stretch_triggered()
{
    video_fullscreen_scale = FULLSCR_SCALE_FULL;
    update_fullscreen_scale_checkboxes(ui, ui->actionFullScreen_stretch);
}

void
MainWindow::on_actionFullScreen_43_triggered()
{
    video_fullscreen_scale = FULLSCR_SCALE_43;
    update_fullscreen_scale_checkboxes(ui, ui->actionFullScreen_43);
}

void
MainWindow::on_actionFullScreen_keepRatio_triggered()
{
    video_fullscreen_scale = FULLSCR_SCALE_KEEPRATIO;
    update_fullscreen_scale_checkboxes(ui, ui->actionFullScreen_keepRatio);
}

void
MainWindow::on_actionFullScreen_int_triggered()
{
    video_fullscreen_scale = FULLSCR_SCALE_INT;
    update_fullscreen_scale_checkboxes(ui, ui->actionFullScreen_int);
}

void
MainWindow::on_actionFullScreen_int43_triggered()
{
    video_fullscreen_scale = FULLSCR_SCALE_INT43;
    update_fullscreen_scale_checkboxes(ui, ui->actionFullScreen_int43);
}

void
MainWindow::on_actionFullScreen_center_triggered()
{
    video_fullscreen_scale = FULLSCR_SCALE_CENTER;
    update_fullscreen_scale_checkboxes(ui, ui->actionFullScreen_center);
}

void
MainWindow::on_actionFullScreen_center43_triggered()
{
    video_fullscreen_scale = FULLSCR_SCALE_CENTER43;
    update_fullscreen_scale_checkboxes(ui, ui->actionFullScreen_center43);
}

void
MainWindow::on_actionFullScreen_int43_vert_triggered()
{
    video_fullscreen_scale = FULLSCR_SCALE_INT43_VERT;
    update_fullscreen_scale_checkboxes(ui, ui->actionFullScreen_int43_vert);
}

void
MainWindow::on_actionAbout_Qt_triggered()
{
    QApplication::aboutQt();
}

void
MainWindow::on_actionAbout_86Box_triggered()
{
    const auto msgBox = new About(this);
    msgBox->exec();
}

void
MainWindow::on_actionDocumentation_triggered()
{
    QDesktopServices::openUrl(QUrl(EMU_DOCS_URL));
}

void
MainWindow::on_actionForce_4_3_display_ratio_triggered()
{
    if (!force_43) {
        force_device_aspect = 0;
        ui->actionForce_device_aspect_ratio->setChecked(false);
    }
    video_toggle_option(ui->actionForce_4_3_display_ratio, &force_43);
    if (vid_resize) {
        const auto widget = ui->stackedWidget->currentWidget();
        ui->stackedWidget->onResize(widget->width(), widget->height());

        for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
            if (renderers[i])
                renderers[i]->onResize(renderers[i]->width(), renderers[i]->height());
        }
    }
    config_save();
}

void
MainWindow::on_actionForce_device_aspect_ratio_triggered()
{
    if (!force_device_aspect) {
        force_43 = 0;
        ui->actionForce_4_3_display_ratio->setChecked(false);
    }
    video_toggle_option(ui->actionForce_device_aspect_ratio, &force_device_aspect);
    if (vid_resize) {
        const auto widget = ui->stackedWidget->currentWidget();
        ui->stackedWidget->onResize(widget->width(), widget->height());

        for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
            if (renderers[i])
                renderers[i]->onResize(renderers[i]->width(), renderers[i]->height());
        }
    }
    config_save();
}

void
MainWindow::on_actionUpdate_mouse_every_CPU_frame_triggered()
{
    force_constant_mouse ^= 1;
    ui->actionUpdate_mouse_every_CPU_frame->setChecked(force_constant_mouse > 0 ? true : false);
    mouse_update_sample_rate();
    config_save();
}

void
MainWindow::on_actionTurbo_triggered(bool checked)
{
    cpu_turbo_button_set(checked);
}

void
MainWindow::on_actionFast_forward_triggered()
{
    runctl_toggle_fast_forward();
}

void
MainWindow::on_actionRemember_size_and_position_triggered()
{
    window_remember ^= 1;
    if (!video_fullscreen) {
        window_w = ui->stackedWidget->width();
        window_h = ui->stackedWidget->height();
        if (!QApplication::platformName().contains("wayland")) {
            window_x = geometry().x();
            window_y = geometry().y();
        }
        for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
            if (window_remember && renderers[i]) {
                auto &settings = *renderers[i]->windowSettings();
                settings.mon_window_w = renderers[i]->windowedGeometry().width();
                settings.mon_window_h = renderers[i]->windowedGeometry().height();
                settings.mon_window_x = renderers[i]->windowedGeometry().x();
                settings.mon_window_y = renderers[i]->windowedGeometry().y();
            }
        }
    }
    ui->actionRemember_size_and_position->setChecked(window_remember);
    config_save();
}

void
MainWindow::on_actionSpecify_dimensions_triggered()
{
    SpecifyDimensions dialog(this);
    dialog.setWindowModality(Qt::WindowModal);
    dialog.exec();
}

void
MainWindow::on_actionHiDPI_scaling_triggered()
{
    dpi_scale ^= 1;
    ui->actionHiDPI_scaling->setChecked(dpi_scale);
    emit resizeContents(ui->stackedWidget->monitor()->mon_scrnsz_x, ui->stackedWidget->monitor()->mon_scrnsz_y);
    for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
        if (renderers[i])
            emit resizeContentsMonitor(renderers[i]->monitor()->mon_scrnsz_x, renderers[i]->monitor()->mon_scrnsz_y, video_monitor_id(renderers[i]->monitor()));
    }
    config_save();
}

void
MainWindow::on_actionHide_status_bar_triggered()
{
    auto w = ui->stackedWidget->width() * (!dpi_scale ? util::screenOfWidget(this)->devicePixelRatio() : 1.);
    auto h = ui->stackedWidget->height() * (!dpi_scale ? util::screenOfWidget(this)->devicePixelRatio() : 1.);

    hide_status_bar ^= 1;
    ui->actionHide_status_bar->setChecked(hide_status_bar);
    statusBar()->setVisible(!hide_status_bar);
#ifdef Q_OS_WINDOWS
    util::setWin11RoundedCorners(main_window->winId(), (hide_status_bar ? false : true));
#endif
    if (vid_resize >= 2) {
        setFixedSize(fixed_size_x, fixed_size_y + menuBar()->height() + (hide_status_bar ? 0 : statusBar()->height()) + (hide_tool_bar ? 0 : ui->toolBar->height()));
    } else {
        int vid_resize_orig = vid_resize;
        vid_resize          = 0;
        emit resizeContents(vid_resize_orig ? w : ui->stackedWidget->monitor()->mon_scrnsz_x, vid_resize_orig ? h : ui->stackedWidget->monitor()->mon_scrnsz_y);
        vid_resize = vid_resize_orig;
        if (vid_resize == 1)
            setFixedSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    }
    config_save();
}

void
MainWindow::on_actionHide_tool_bar_triggered()
{
    auto w = ui->stackedWidget->width() * (!dpi_scale ? util::screenOfWidget(this)->devicePixelRatio() : 1.);
    auto h = ui->stackedWidget->height() * (!dpi_scale ? util::screenOfWidget(this)->devicePixelRatio() : 1.);

    hide_tool_bar ^= 1;
    ui->actionHide_tool_bar->setChecked(hide_tool_bar);
    ui->toolBar->setVisible(!hide_tool_bar);
    if (vid_resize >= 2) {
        setFixedSize(fixed_size_x, fixed_size_y + menuBar()->height() + (hide_status_bar ? 0 : statusBar()->height()) + (hide_tool_bar ? 0 : ui->toolBar->height()));
    } else {
        int vid_resize_orig = vid_resize;
        vid_resize          = 0;
        emit resizeContents(vid_resize_orig ? w : ui->stackedWidget->monitor()->mon_scrnsz_x, vid_resize_orig ? h : ui->stackedWidget->monitor()->mon_scrnsz_y);
        vid_resize = vid_resize_orig;
        if (vid_resize == 1)
            setFixedSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    }
    config_save();
}

void
MainWindow::on_actionUpdate_status_bar_icons_triggered()
{
    update_icons ^= 1;
    ui->actionUpdate_status_bar_icons->setChecked(update_icons);

    /* Prevent icons staying when disabled during activity. */
    status->clearActivity();

    config_save();
}

void
MainWindow::on_actionShow_USB_activity_triggered()
{
    usb_activity ^= 1;
    ui->actionShow_USB_activity->setChecked(usb_activity);

    /* Prevent the USB icon staying lit when disabled during activity. */
    status->clearActivity();

    config_save();
}

void
MainWindow::toggleFullscreenUI()
{
    if (video_fullscreen == 0)
        return;

    fullscreen_ui_visible ^= 1;

    if (fullscreen_ui_visible) {
        // UI is being shown - save mouse capture state and release if captured
        mouse_was_captured = (mouse_capture != 0);
        if (mouse_was_captured) {
            plat_mouse_capture(0);
        }
    } else {
        // UI is being hidden - restore previous mouse capture state
        if (mouse_was_captured) {
            plat_mouse_capture(1);
        }
    }

    ui->menubar->setVisible(fullscreen_ui_visible);
    ui->statusbar->setVisible(fullscreen_ui_visible && !hide_status_bar);
    ui->toolBar->setVisible(fullscreen_ui_visible && !hide_tool_bar);
}

void
MainWindow::on_actionTake_screenshot_triggered()
{
    startblit();
    video_monitor_for_each([](monitor_t *monitor, void *) {
        if (monitor->flags & VIDEO_MONITOR_SCREENSHOT)
            ++monitor->mon_screenshots;
    }, nullptr);
    endblit();
    device_force_redraw();
}

void
MainWindow::on_actionTake_raw_screenshot_triggered()
{
    startblit();
    video_monitor_for_each([](monitor_t *monitor, void *) {
        if (monitor->flags & VIDEO_MONITOR_SCREENSHOT)
            ++monitor->mon_screenshots_raw;
    }, nullptr);
    endblit();
    device_force_redraw();
}

void
MainWindow::on_actionCopy_screenshot_triggered()
{
    startblit();
    video_monitor_for_each([](monitor_t *monitor, void *) {
        if (monitor->flags & VIDEO_MONITOR_SCREENSHOT)
            ++monitor->mon_screenshots_clipboard;
    }, nullptr);
    endblit();
    device_force_redraw();
}

void
MainWindow::on_actionCopy_raw_screenshot_triggered()
{
    startblit();
    video_monitor_for_each([](monitor_t *monitor, void *) {
        if (monitor->flags & VIDEO_MONITOR_SCREENSHOT)
            ++monitor->mon_screenshots_raw_clipboard;
    }, nullptr);
    endblit();
    device_force_redraw();
}

void
MainWindow::on_actionMute_Unmute_triggered()
{
    sound_muted ^= 1;
    config_save();
    status->updateSoundIcon();
    ui->actionMute_Unmute->setText(sound_muted ? tr("&Unmute") : tr("&Mute"));
}

void
MainWindow::on_actionSound_gain_triggered()
{
    SoundGain gain(this);
    gain.exec();
}

void
MainWindow::showMidiLcd(bool show)
{
    if (!midiLcd) {
        if (!show)
            return;
        midiLcd = new MidiLcdWindow(this);
        connect(midiLcd, &MidiLcdWindow::visibilityChanged, this, [this](bool visible) {
            ui->actionMIDI_LCD->setChecked(visible);
            midiLcd->saveSettings();
            config_save();
        });
    }
    midiLcd->setVisible(show);
}

void
MainWindow::showSoftKeyboard(bool show)
{
    if (!softKeyboard) {
        if (!show)
            return;
        softKeyboard = new SoftKeyboardWindow(this);
        connect(softKeyboard, &SoftKeyboardWindow::visibilityChanged, this, [this](bool visible) {
            ui->actionSoftware_keyboard->setChecked(visible);
            softKeyboard->saveSettings();
            config_save();
        });
    }
    softKeyboard->setVisible(show);
    if (show)
        softKeyboard->raise();
}

/* The list is built each time the menu opens, as the settings may have
   changed the device. Models::Devices() keeps the table until the settings
   dialog closes, so the devices that have to look for files (ROMs, CLAP
   plugins) are not checked again on every opening. */
void
MainWindow::refreshMidiOutMenu()
{
    for (QAction *action : midiOutGroup->actions())
        delete action;

    /* The devices go above the separator and "Restart device" from the .ui. */
    QAction   *first      = ui->menuMIDI->actions().value(0);
    const bool systemMidi = !strcmp(midi_out_device_get_internal_name(midi_output_device_current),
                                    SYSTEM_MIDI_INTERNAL_NAME);
    QAction   *none       = nullptr;
    bool       listed     = false;

    const auto addEntry = [&](const QString &name, int device, int port, bool current) {
        auto *action = new QAction(name, ui->menuMIDI);
        ui->menuMIDI->insertAction(first, action);
        action->setCheckable(true);
        action->setChecked(current);
        midiOutGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, device, port, current] {
            if (!current)
                switchMidiOut(device, port);
        });
        listed |= current;
        return action;
    };

    /* The emulation sends to an open System MIDI port from its own thread,
       through the RtMidi object that also lists the host's ports. */
    if (systemMidi)
        runctl_sync_pause();

    for (const auto &midi : Models::Devices(midi_out_device_getdevice, midi_out_device_get_internal_name,
                                            midi_out_device_available, 0)) {
        if (!midi.available)
            continue;

        const bool current = (midi.id == midi_output_device_current);
#ifdef USE_RTMIDI
        /* One entry for each port of the host, as the device's settings
           list them. RtMidi opens the first port when the configured one
           is gone. */
        if (!strcmp(midi_out_device_get_internal_name(midi.id), SYSTEM_MIDI_INTERNAL_NAME)) {
            const int ports = rtmidi_out_get_num_devs();
            int       port  = config_get_int(SYSTEM_MIDI_NAME, "midi", 0);

            if ((port < 0) || (port >= ports))
                port = 0;
            for (int i = 0; i < ports; i++) {
                char name[512] = { 0 };

                rtmidi_out_get_dev_name(i, name);
                addEntry(QString("%1: %2").arg(midi.name, QString::fromUtf8(name).simplified()),
                         midi.id, i, current && (i == port));
            }
            continue;
        }
#endif
        QAction *action = addEntry(midi.name, midi.id, -1, current);
        if (midi.id == 0)
            none = action;
    }

    if (systemMidi)
        runctl_sync_resume();

    /* As in the settings, a configured device that can't be used, for
       example with its plugin missing, shows as None. */
    if (!listed && none)
        none->setChecked(true);

    /* System MIDI only reopens the host's port: a module on the other end
       doesn't restart. */
    ui->actionMIDI_restart_device->setEnabled(listed && (midi_output_device_current > 0) && !systemMidi);
}

/* Like plugging a module into the MIDI port, or switching it off and on
   again when it's the same device: it starts from its power-on state, while
   the rest of the machine keeps running. A System MIDI port is chosen with
   port 0 and up. */
void
MainWindow::switchMidiOut(int device, int port)
{
    bool changed = (device != midi_output_device_current);

    if (port >= 0)
        changed |= (port != config_get_int(SYSTEM_MIDI_NAME, "midi", 0));

    runctl_sync_pause();
    midi_output_device_current = device;
    if (port >= 0)
        config_set_int(SYSTEM_MIDI_NAME, "midi", port);
    midi_config_changed();
    if (changed)
        config_save();
    runctl_sync_resume();

    if (changed)
        emitVmmSignal();
}

void
MainWindow::setSendKeyboardInput(bool enabled)
{
    send_keyboard_input = enabled;
}

void
MainWindow::updateUiPauseState()
{
    updateMenuKeyboardState();
    run_status_t st;
    runctl_status(&st);
    /* Locked while automation has the controls or a blocking reason (debugger, sync, fatal) is set. */
    updateFrontPanel((st.pause_reasons & RUN_PAUSE_POWER) != 0);
    if (frontPower) frontPower->setEnabled(!st.claims && st.state != RUN_STOPPING);
    ui->actionPause->setEnabled(runctl_can_toggle_pause(&st));
    const auto pause_icon   = dopause ? QIcon(":/menuicons/qt/icons/run.ico") : QIcon(":/menuicons/qt/icons/pause.ico");
    const auto tooltip_text = dopause ? QString(tr("Resume execution")) : QString(tr("Pause execution"));
    const auto menu_text    = dopause ? QString(tr("Re&sume")) : QString(tr("&Pause"));
    ui->actionPause->setIcon(pause_icon);
    ui->actionPause->setToolTip(tooltip_text);
    ui->actionPause->setText(menu_text);
    emit vmmRunningStateChanged(static_cast<VMManagerProtocol::RunningState>(window_blocked ? (dopause ? VMManagerProtocol::RunningState::PausedWaiting : VMManagerProtocol::RunningState::RunningWaiting) : (VMManagerProtocol::RunningState) dopause));
}

/* Fast forward can be set from the menu, the accelerator or automation;
   the check, the lock and the muted sound icon follow runctl. */
void
MainWindow::updateUiFastForwardState()
{
    run_status_t st;
    runctl_status(&st);
    ui->actionFast_forward->setEnabled(!(st.pause_reasons & RUN_PAUSE_POWER) && runctl_can_toggle_fast_forward(&st));
    ui->actionFast_forward->setChecked(st.mode == RUN_MODE_FAST);
    if (status)
        status->updateSoundIcon();
}

void
MainWindow::updateStatusEmptyIcons()
{
    if (status != nullptr)
        status->refreshEmptyIcons();
}

void
MainWindow::on_actionPreferences_triggered()
{
    /* Another instance may have changed the preferences since they were loaded. */
    config_load_global();

    /* The manager page is only shown under the built-in VM manager. This machine
       is running, so the manager's system directory cannot be changed. */
    Preferences preferences(vmm_supervised && !vmm_disabled, true, this);
    preferences.setModal(true);
    preferences.setWindowModality(Qt::WindowModal);
    preferences.setWindowFlag(Qt::CustomizeWindowHint, true);
    preferences.setWindowFlag(Qt::WindowTitleHint, true);
    preferences.setWindowFlag(Qt::WindowSystemMenuHint, false);
    preferences.exec();

    switch (preferences.result()) {
        default:
            break;
        case QDialog::Accepted:
            applyGlobalPreferences();
            emit vmmGlobalConfigurationChanged();
            break;
        case QDialog::Rejected:
            /* They were still reloaded. */
            applyGlobalPreferences();
            break;
    }
}

/* Applies the global preferences once they were saved or reloaded. */
void
MainWindow::applyGlobalPreferences()
{
    const auto ffmpegPath = qt_video_input_ffmpeg_executable(QString::fromUtf8(video_input_ffmpeg)).toUtf8();
    if (appliedVideoInputFfmpegPath != ffmpegPath) {
        appliedVideoInputFfmpegPath = ffmpegPath;
        if (cpu_thread_running && (*input_route_graph(INPUT_ROUTE_VIDEO) ||
                                   video_input_mode == VIDEO_INPUT_FILE || video_input_mode == VIDEO_INPUT_STREAM))
            runctl_call_wait([](void *) { video_input_apply(); }, nullptr);
    }

    const auto size = centralWidget()->size();
#ifdef HAS_COLOR_SCHEME_HINT
    util::applyColorScheme();
#endif
    /* After the color scheme, which the default style may depend on */
    util::applyStyle();

    Preferences::loadTranslators(QCoreApplication::instance());
    Preferences::reloadStrings();
    ui->retranslateUi(this);
    QString vmname(vm_name);
    if (vmname.at(vmname.size() - 1) == '"' || vmname.at(vmname.size() - 1) == '\'')
        vmname.truncate(vmname.size() - 1);
    setWindowTitle(QString("%1 - %2 %3").arg(vmname, EMU_NAME, EMU_VERSION_FULL));
    const QString msg  = status->getMessage();
    const bool    post = status->isPostMessage();
    status.reset(new MachineStatus(this));
    refreshMediaMenu();
    status->message(msg, post);
    connect(this, &MainWindow::updateStatusBarTip, status.get(), &MachineStatus::updateTip);
    connect(this, &MainWindow::statusBarMessage, status.get(), &MachineStatus::message, Qt::QueuedConnection);

    /* Keep the size of the screen while the menus and the status bar change. */
    QTimer::singleShot(200, this, [this, size] () {
        if (video_fullscreen || isMaximized())
            return;
        centralWidget()->setFixedSize(size);
        QApplication::processEvents();
        /* Only preserve the viewport while relaying out the translated UI.
           The outer window constrains fixed modes; the viewport must still
           be able to follow the guest's next resolution change. */
        centralWidget()->setFixedSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        /* A style can change the menu and tool bar heights. Resize the
           outer window to keep the display size unchanged. */
        if (vid_resize != 1) {
            emit resizeContents(vid_resize == 2 ? fixed_size_x : ui->stackedWidget->monitor()->mon_scrnsz_x,
                                vid_resize == 2 ? fixed_size_y : ui->stackedWidget->monitor()->mon_scrnsz_y);
        } else {
            const int barsHeight = menuBar()->height()
                + (statusBar()->height() * !hide_status_bar)
                + (ui->toolBar->height() * !hide_tool_bar);
            resize(size.width(), size.height() + barsHeight);
        }
    });

    updateShortcuts();
    updateMouseStrings();
}

void
MainWindow::showManagerSettings(const QString &target, int row)
{
    if (findChild<Settings *>() || QApplication::activeModalWidget())
        return;
    managerTarget = target;
    managerRow = row;
    showSettings();
    managerTarget.clear();
}

void
MainWindow::showSettings()
{
    if (findChild<Settings *>() == nullptr)
        ui->actionSettings->trigger();
}

void
MainWindow::hardReset()
{
    ui->actionHard_Reset->trigger();
}

void
MainWindow::togglePause()
{
    ui->actionPause->trigger();
}

void
MainWindow::changeEvent(QEvent *event)
{
#ifdef Q_OS_WINDOWS
    if (event->type() == QEvent::LanguageChange) {
        auto size = this->centralWidget()->size();
        QApplication::setFont(Preferences::getUIFont());
        processEventsOnlyWhenPausedOrModal();
        if (!isFullScreen() && !isMaximized()) {
            main_window->centralWidget()->setFixedSize(size);
            processEventsOnlyWhenPausedOrModal();
            main_window->centralWidget()->setFixedSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        }
    }
#endif
    QWidget::changeEvent(event);
    if (isVisible()) {
        monitor_primary_settings.mon_window_maximized = isMaximized();
        config_save();
    }
    /* The renderer can get its resize event before the window reports being
       maximized, so redo the stretch mode once the state is known. */
    if (event->type() == QEvent::WindowStateChange) {
        const auto widget = ui->stackedWidget->currentWidget();
        if (widget)
            ui->stackedWidget->onResize(widget->width(), widget->height());
    }
}

void
MainWindow::reloadAllRenderers()
{
    reload_renderers = true;
}

void
MainWindow::on_actionRenderer_options_triggered()
{
    if (const auto dlg = ui->stackedWidget->getOptions(this)) {
        if (dlg->exec() == QDialog::Accepted) {
            if (ui->stackedWidget->reloadRendererOption()) {
                ui->stackedWidget->switchRenderer(static_cast<RendererStack::Renderer>(vid_api));
                {
                    for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
                        if (renderers[i] && renderers[i]->wantsWindowShown() && renderers[i]->reloadRendererOption() && renderers[i]->hasOptions()) {
                            renderers[i]->switchRenderer(static_cast<RendererStack::Renderer>(vid_api));
                        }
                    }
                }
            } else
                for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
                    if (renderers[i] && renderers[i]->hasOptions())
                        renderers[i]->reloadOptions();
                }
            config_save();
        } else if (reload_renderers && ui->stackedWidget->reloadRendererOption()) {
            reload_renderers = false;
            ui->stackedWidget->switchRenderer(static_cast<RendererStack::Renderer>(vid_api));
            {
                for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
                    if (renderers[i] && renderers[i]->wantsWindowShown()) {
                        renderers[i]->switchRenderer(static_cast<RendererStack::Renderer>(vid_api));
                    }
                }
            }
        }
    }
}

void
MainWindow::on_actionBus_devices_triggered()
{
    BusDeviceList dialog(this);
    dialog.exec();
}

void
MainWindow::on_actionMemory_viewer_triggered()
{
    /* One viewer at a time: it owns the debugger while it is open. */
    static QPointer<MemoryViewer> viewer;

    if (!viewer) {
        viewer = new MemoryViewer(this);
        viewer->show();
    }
    viewer->raise();
    viewer->activateWindow();
}

QScreen *
MainWindow::hostScreenForMonitor(int id) const
{
    const auto screens = QGuiApplication::screens();
#ifdef Q_OS_WINDOWS
    /* Windows numbers its displays in their device names, "\\.\DISPLAYn",
       which need not follow the order Qt lists them in. */
    for (auto *screen : screens) {
        const QString name   = screen->name();
        const int     at     = name.lastIndexOf(QStringLiteral("DISPLAY"), -1, Qt::CaseInsensitive);
        bool          number = false;
        if (at >= 0 && name.mid(at + 7).toInt(&number) == id + 1 && number)
            return screen;
    }
#endif
    return (id >= 0 && id < screens.size()) ? screens[id] : nullptr;
}

void
MainWindow::updateSecondaryFullscreen()
{
    const bool fullscreen = video_fullscreen && isFullScreen();
    auto      *mainScreen = util::screenOfWidget(this);

    for (int slot = 1; slot < static_cast<int>(renderers.size()); slot++) {
        auto *window = renderers[slot].get();
        if (!window)
            continue;

        /* Monitor n goes to host screen n, unless that is the main window's
           screen or the host has fewer screens: then it stays a window. */
        QScreen *screen = nullptr;
        if (fullscreen && window->wantsWindowShown() && window->monitor() && !window->isHidden())
            screen = hostScreenForMonitor(video_monitor_id(window->monitor()));
        if (screen == mainScreen)
            screen = nullptr;

        if (screen) {
            window->enterHostFullscreen(screen);
        } else if (window->isHostFullscreen()) {
            window->leaveHostFullscreen();
            if (auto *monitor = window->monitor(); monitor && vid_resize == 0)
                emit resizeContentsMonitor(monitor->mon_scrnsz_x, monitor->mon_scrnsz_y, video_monitor_id(monitor));
        }
    }
}

void
MainWindow::showSecondaryWindow(RendererStack *window, bool shown)
{
    if (!window)
        return;

    if (shown) {
        if (window->isVisible())
            return;
        window->show();
        const auto &settings = *window->windowSettings();
        if (window_remember && (settings.mon_window_w > 0) && (settings.mon_window_h > 0)) {
            window->setGeometry(settings.mon_window_x < 120 ? 120 : settings.mon_window_x,
                                settings.mon_window_y < 120 ? 120 : settings.mon_window_y,
                                settings.mon_window_w > 2048 ? 2048 : settings.mon_window_w,
                                settings.mon_window_h > 2048 ? 2048 : settings.mon_window_h);
        }
        window->switchRenderer(static_cast<RendererStack::Renderer>(vid_api));
        window->setMouseTracking(true);
        window->show();
        return;
    }

    /* A window going away cannot keep the pointer. */
    if (mouse_capture && captureRenderer == window)
        emit setMouseCapture(false);
    if (window->isVisible() && window_remember) {
        auto &settings        = *window->windowSettings();
        settings.mon_window_w = window->windowedGeometry().width();
        settings.mon_window_h = window->windowedGeometry().height();
        settings.mon_window_x = window->windowedGeometry().x();
        settings.mon_window_y = window->windowedGeometry().y();
    }
    window->hide();
}

void
MainWindow::setSecondaryWindowHidden(RendererStack *window, bool hidden)
{
    if (!window || !window->windowSettings())
        return;

    window->windowSettings()->mon_window_hidden = hidden ? 1 : 0;
    showSecondaryWindow(window, window->wantsWindowShown());
    if (video_fullscreen)
        updateSecondaryFullscreen();
    config_save();
}

void
MainWindow::updateSecondaryMonitorsMenu()
{
    auto *menu = ui->menuSecondary_monitors;
    menu->clear();
    for (int slot = 1; slot < static_cast<int>(renderers.size()); slot++) {
        const auto *window = renderers[slot].get();
        if (!window || !window->monitor() || !window->windowSettings())
            continue;
        /* Named after what the window shows now: with the main window
           showing this monitor, its window shows the primary one. */
        auto *action = menu->addAction(RendererStack::monitorName(window->monitor()));
        action->setData(slot);
        action->setCheckable(true);
        action->setChecked(!window->windowSettings()->mon_window_hidden);
    }
    menu->setEnabled(show_second_monitors && !menu->isEmpty());
}

void
MainWindow::on_actionShow_non_primary_monitors_triggered()
{
    setNonPrimaryMonitorsVisible(ui->actionShow_non_primary_monitors->isChecked());
}

void
MainWindow::setNonPrimaryMonitorsVisible(bool visible)
{
    if (bool(show_second_monitors) == visible)
        return;
    show_second_monitors = visible;
    ui->actionShow_non_primary_monitors->setChecked(visible);

    for (int slot = 1; slot < static_cast<int>(renderers.size()); slot++) {
        if (renderers[slot])
            showSecondaryWindow(renderers[slot].get(), renderers[slot]->wantsWindowShown());
    }
    updateSecondaryMonitorsMenu();
    if (video_fullscreen)
        updateSecondaryFullscreen();
    config_save();
}

void
MainWindow::on_actionOpen_screenshots_folder_triggered()
{
    static_cast<void>(QDir(QString(usr_path) + QString("/screenshots/")).mkpath("."));
    QDesktopServices::openUrl(QUrl(QString("file:///") + usr_path + QString("/screenshots/")));
}

void
MainWindow::on_actionOpen_printer_tray_triggered()
{
    static_cast<void>(QDir(QString(usr_path) + QString("/printer/")).mkpath("."));
    QDesktopServices::openUrl(QUrl(QString("file:///") + usr_path + QString("/printer/")));
}

void
MainWindow::on_actionApply_fullscreen_stretch_mode_when_maximized_triggered(bool checked)
{
    video_fullscreen_scale_maximized = checked;

    const auto widget = ui->stackedWidget->currentWidget();
    ui->stackedWidget->onResize(widget->width(), widget->height());

    for (int i = 1; i < static_cast<int>(renderers.size()); i++) {
        if (renderers[i])
            renderers[i]->onResize(renderers[i]->width(), renderers[i]->height());
    }

    device_force_redraw();
    config_save();
}

void
MainWindow::on_actionCursor_Puck_triggered()
{
    tablet_tool_type = 0;
    config_save();
}

void
MainWindow::on_actionMouse_triggered()
{
    mouse_input_mode         = 0;
    mouse_input_mode_initial = 0;
    updateMouseStrings();
    config_save();
}

void
MainWindow::on_actionTablet_triggered()
{
    mouse_input_mode         = 1;
    mouse_input_mode_initial = 1;
    updateMouseStrings();
    config_save();
}

void
MainWindow::on_actionTablet_Crosshair_triggered()
{
    mouse_input_mode         = 2;
    mouse_input_mode_initial = 2;
    updateMouseStrings();
    config_save();
}

void
MainWindow::on_actionPen_triggered()
{
    tablet_tool_type = 1;
    config_save();
}

void
MainWindow::on_actionACPI_Shutdown_triggered()
{
    runctl_call_wait([](void *) { machine_power_button_press(); }, nullptr);
}

/* A hard power off is equivalent to exiting 86Box. */
void
MainWindow::on_actionPower_off_triggered()
{
    if (confirm_exit && confirm_exit_cmdl) {
        QMessageBox questionbox(QMessageBox::Icon::Warning, EMU_NAME, tr("Powering off the emulated machine may cause data loss. Are you sure you want to continue?"), QMessageBox::Yes | QMessageBox::No, this);
        questionbox.setDefaultButton(QMessageBox::No);
        questionbox.exec();
        if (questionbox.result() != QMessageBox::Yes)
            return;
    }

    skip_exit_confirmation = true;
    on_actionExit_triggered();
}

void
MainWindow::on_actionCGA_composite_settings_triggered()
{
    isNonPause = true;
    CGASettingsDialog dialog;
    dialog.setModal(true);
    dialog.exec();
    isNonPause = false;
    config_save();
}


// Extract the 8x16 ASCII glyphs from the installed IBM VGA option ROM.
// If the ROM is absent the message remains available in the system fixed font.
static QPixmap
powerMessage()
{
    FILE *fp = rom_fopen("roms/video/vga/ibm_vga.bin", const_cast<char *>("rb"));
    if (!fp) return {};
    unsigned char font[128][16];
    const bool ok = !fseek(fp, 0x6eba, SEEK_SET) && fread(font, 1, sizeof(font), fp) == sizeof(font);
    fclose(fp);
    if (!ok || font['A'][4] != 0x6c) return {};
    const QByteArray text("VM is powered off");
    QImage image(text.size() * 9, 16, QImage::Format_RGB32);
    image.fill(Qt::black);
    for (int i=0;i<text.size();++i)
        for (int y=0;y<16;++y)
            for (int x=0;x<8;++x)
                if (font[static_cast<unsigned char>(text.at(i))][y] & (128 >> x))
                    image.setPixel(i*9+x,y,qRgb(170,170,170));
    return QPixmap::fromImage(image.scaled(image.size()*2,Qt::IgnoreAspectRatio,Qt::FastTransformation));
}

#ifdef PHYSICAL_STORAGE
// A VM has one front panel. Keep at most one audio tick outstanding, and
// never wait for the mixer or retain a window pointer on the CPU thread.
enum class CoastState { Idle, Ready, Pending };
static std::atomic<CoastState> coastState{CoastState::Idle};
#endif

void MainWindow::setupFrontPanel()
{
    if (!expansion_mode) return;
    powerScreen = new QLabel(ui->centralwidget);
    powerScreen->setObjectName("poweredOffScreen");
    powerScreen->setAlignment(Qt::AlignCenter);
    powerScreen->setStyleSheet("background: black; color: #aaa;");
    powerScreen->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
    const auto message=powerMessage();
    powerScreen->setAccessibleName(tr("VM is powered off"));
    if (!message.isNull()) powerScreen->setPixmap(message);
    else {
        powerScreen->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        powerScreen->setText(tr("VM is powered off"));
    }
    ui->verticalLayout->addWidget(powerScreen);
    powerScreen->hide();

    frontPower = new QAction(ui->actionACPI_Shutdown->icon(),tr("Power"),this);
    frontPower->setObjectName("frontPower");
    frontPower->setToolTip(tr("Power button (hold for 4 seconds to force power off)"));
    ui->menuAction->insertAction(ui->actionACPI_Shutdown,frontPower);
    auto *button=new QToolButton(ui->toolBar);
    auto sync=[this,button] {
        button->setIcon(frontPower->icon());
        button->setToolTip(frontPower->toolTip());
        button->setAccessibleName(frontPower->text());
        button->setEnabled(frontPower->isEnabled());
    };
    sync();
    connect(frontPower,&QAction::changed,button,sync);
    button->setIconSize(ui->toolBar->iconSize());
    connect(ui->toolBar,&QToolBar::iconSizeChanged,button,&QToolButton::setIconSize);
    ui->toolBar->insertWidget(ui->actionPause,button);
    ui->toolBar->removeAction(ui->actionACPI_Shutdown);
    auto *hold=new QTimer(this);
    hold->setTimerType(Qt::PreciseTimer);
    hold->setSingleShot(true);
    hold->setInterval(4000);
    connect(frontPower,&QAction::triggered,this,[] {
        runctl_call([](void *) {
            if (runctl_pause_reasons() & RUN_PAUSE_POWER) {
                pc_reset_hard();
                runctl_resume(RUN_PAUSE_USER);
                runctl_resume(RUN_PAUSE_SLEEP);
                runctl_resume(RUN_PAUSE_POWER);
            } else if (machine_power_button_type()==POWER_BUTTON_ACPI && acpi_front_button_handled()) {
                machine_power_button_press();
                runctl_resume(RUN_PAUSE_SLEEP);
            } else {
                plat_power_off();
            }
        },nullptr);
    });
    button->setObjectName("frontPowerButton");
    connect(button,&QToolButton::pressed,this,[this,hold] {
        if (!(runctl_pause_reasons() & RUN_PAUSE_POWER) && machine_power_button_type()==POWER_BUTTON_ACPI)
            hold->start();
        frontPower->trigger();
    });
    connect(button,&QToolButton::released,hold,&QTimer::stop);
    connect(hold,&QTimer::timeout,this,[button] {
        if (button->isDown()) runctl_call([](void *) {
            if (!(runctl_pause_reasons() & RUN_PAUSE_POWER)) acpi_front_override();
        },nullptr);
    });
    liveBoard=new QAction(QIcon(":/settings/qt/icons/machine.ico"),tr("Live view"),this);
    liveBoard->setObjectName("liveBoard");
    ui->menuTools->addAction(liveBoard);
    ui->toolBar->insertAction(ui->actionSettings,liveBoard);
    connect(liveBoard,&QAction::triggered,this,[this] {
        if (auto *opened=findChild<QDialog *>("expansionLive")) {
            opened->showNormal();
            opened->raise();
            opened->activateWindow();
        } else SettingsExpansion::openLive(this);
    });
    coastTimer=new QTimer(this);
#ifdef PHYSICAL_STORAGE
    coastTimer->setTimerType(Qt::PreciseTimer);
    connect(coastTimer,&QTimer::timeout,this,[this] {
        auto expected=CoastState::Ready;
        if (!coastState.compare_exchange_strong(expected,CoastState::Pending)) {
            if (expected==CoastState::Idle) coastTimer->stop();
            return;
        }
        runctl_call([](void *) {
            const bool more=runctl_state()==RUN_PAUSED &&
                            (runctl_pause_reasons() & RUN_PAUSE_POWER) && sound_coast_tick();
            auto pending=CoastState::Pending;
            coastState.compare_exchange_strong(pending,more ? CoastState::Ready : CoastState::Idle);
        },nullptr);
    });
#endif
}

void MainWindow::updateFrontPanel(bool off)
{
    if (!frontPower || off==!powerScreen->isHidden()) return;
    if (off) {
        if (mouse_capture) plat_mouse_capture(0);
#ifdef PHYSICAL_STORAGE
        coastState=CoastState::Ready;
        coastTimer->start(20);
#endif
    } else {
        coastTimer->stop();
    }
    toolbar_label->setVisible(!off);
    powerScreen->setVisible(off);
    ui->stackedWidget->setVisible(!off);
    frontPower->setText(off ? tr("Power on") : tr("Power"));
    frontPower->setToolTip(off ? tr("Power on") : tr("Power button (hold for 4 seconds to force power off)"));
    frontPower->setIcon(off ? QIcon(":/menuicons/qt/icons/run.ico") : ui->actionACPI_Shutdown->icon());
    for (auto *action:{ui->actionHard_Reset,ui->actionHard_reset_into_setup,ui->actionCtrl_Alt_Del,
                       ui->actionCtrl_Alt_Esc,ui->actionNon_maskable_interrupt})
        action->setEnabled(!off);
    if (off) ui->actionACPI_Shutdown->setEnabled(false);
    else updatePowerOffAction();
}
