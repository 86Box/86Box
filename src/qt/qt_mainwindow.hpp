#ifndef QT_MAINWINDOW_HPP
#define QT_MAINWINDOW_HPP

#include <QMainWindow>
#include <QByteArray>
#include <QLabel>
#include <QEvent>
#include <QFocusEvent>
#include <QLabel>
#include <QShortcut>
#include <QIcon>
#include <QPointer>

#include <memory>
#include <vector>
#include <shared_mutex>
#include <mutex>
#include <atomic>

#include "qt_vmmanager_protocol.hpp"

struct monitor_t;

class MediaMenu;
class RendererStack;
class VideoOutputRouter;
class QActionGroup;

namespace Ui {
class MainWindow;
}

class MachineStatus;
class MidiLcdWindow;
class SoftKeyboardWindow;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    std::atomic_bool previewRequested{false};
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

    void         showMessage(int flags, const QString &header, const QString &message, bool richText);
    QString      getTitle();
    void         blitToWidget(int x, int y, int w, int h, monitor_t *monitor);
    void         setNonPrimaryMonitorsVisible(bool visible);
    void         applyVideoOutputRoutes();
    QSize        getRenderWidgetSize();
    void         setSendKeyboardInput(bool enabled);
    void         reloadAllRenderers();
    bool         isMainWindowOrRendererActive() const;
    /* Hide or show one secondary monitor window on its own, and remember it. */
    void         setSecondaryWindowHidden(RendererStack *window, bool hidden);
    QShortcut   *windowedShortcut;
    QKeySequence FindAcceleratorSeq(const char *name);
    bool         keyMatchesAccelerator(const QKeyEvent *ke, const char *name);

    QString mouseStringUncaptured;
    QString mouseStringCaptured;
    QString inputStringUncaptured;
    QString inputStringCaptured;
    void    updateMouseStrings();

    std::vector<std::unique_ptr<RendererStack>> renderers;
signals:
    void paint(const QImage &image);
    void resizeContents(int w, int h);
    void resizeContentsMonitor(int w, int h, int monitor_index);
    void statusBarMessage(const QString &msg, bool post);
    void updateStatusBarPanes();
    void updateStatusBarActivity(int tag, bool active);
    void updateStatusBarEmpty(int tag, bool empty);
    void updateStatusBarTip(int tag);
    void updateMenuResizeOptions();
    void updateWindowRememberOption();
    void initRendererMonitor(monitor_t *monitor);
    void destroyRendererMonitor(int monitor_index);
    void initRendererMonitorForNonQtThread(monitor_t *monitor);
    void destroyRendererMonitorForNonQtThread(int monitor_index);
    void forceInterpretationCompleted();
    void hardResetCompleted();

    void setTitle(const QString &title);
    void setFullscreen(bool state);
    void setMouseCapture(bool state);

    void showMessageForNonQtThread(int flags, const QString &header, const QString &message, bool richText, std::atomic_bool *done);

    void vmmRunningStateChanged(VMManagerProtocol::RunningState state);
    void vmmConfigurationChanged();
    void vmmPreview(const QImage &frame);
    void vmmGlobalConfigurationChanged();
public slots:
    void emitVmmSignal();
    void setVmmSupervised(bool supervised);
    void applyGlobalPreferences();
    void showSettings();
    void showManagerSettings(const QString &target, int row);
    void hardReset();
    void togglePause();
    void initRendererMonitorSlot(monitor_t *monitor);
    void destroyRendererMonitorSlot(int monitor_index);
    void updateStatusEmptyIcons();
    void updateUiPauseState();
    void updateUiFastForwardState();
private slots:
    void on_actionForce_interpretation_triggered();
    void on_actionFullscreen_triggered();
    void on_actionSettings_triggered();
    void on_actionExit_triggered();
    void on_actionUpdate_mouse_every_CPU_frame_triggered();
    void on_actionPause_triggered();
    void on_actionToggle_OSD_triggered();
    void on_actionCtrl_Alt_Del_triggered();
    void on_actionCtrl_Alt_Esc_triggered();
    void on_actionSend_underscore_triggered();
    void on_actionNon_maskable_interrupt_triggered();
    void on_actionHard_Reset_triggered();
    void on_actionHard_reset_into_setup_triggered();
    void on_actionRight_CTRL_is_left_ALT_triggered();
    void on_actionKeyboard_requires_capture_triggered();
    void on_actionResizable_window_triggered(bool checked);
    void on_action0_5x_triggered();
    void on_action1x_triggered();
    void on_action1_5x_triggered();
    void on_action2x_triggered();
    void on_action3x_triggered();
    void on_action4x_triggered();
    void on_action5x_triggered();
    void on_action6x_triggered();
    void on_action7x_triggered();
    void on_action8x_triggered();
    void on_actionLinear_triggered();
    void on_actionNearest_triggered();
    void on_actionFullScreen_int_triggered();
    void on_actionFullScreen_int43_triggered();
    void on_actionFullScreen_center_triggered();
    void on_actionFullScreen_center43_triggered();
    void on_actionFullScreen_int43_vert_triggered();
    void on_actionFullScreen_keepRatio_triggered();
    void on_actionFullScreen_43_triggered();
    void on_actionFullScreen_stretch_triggered();
    void on_actionDocumentation_triggered();
    void on_actionAbout_86Box_triggered();
    void on_actionAbout_Qt_triggered();
    void on_actionForce_4_3_display_ratio_triggered();
    void on_actionForce_device_aspect_ratio_triggered();
    void on_actionRemember_size_and_position_triggered();
    void on_actionSpecify_dimensions_triggered();
    void on_actionHiDPI_scaling_triggered();
    void on_actionHide_status_bar_triggered();
    void on_actionHide_tool_bar_triggered();
    void on_actionUpdate_status_bar_icons_triggered();
    void on_actionShow_USB_activity_triggered();
    void on_actionTake_screenshot_triggered();
    void on_actionTake_raw_screenshot_triggered();
    void on_actionCopy_screenshot_triggered();
    void on_actionCopy_raw_screenshot_triggered();
    void toggleFullscreenUI();
    void on_actionMute_Unmute_triggered();
    void on_actionSound_gain_triggered();
    void on_actionPreferences_triggered();
    void on_actionRenderer_options_triggered();
    void on_actionTurbo_triggered(bool checked);
    void on_actionFast_forward_triggered();

    void refreshMediaMenu();
    void showMessage_(int flags, const QString &header, const QString &message, bool richText, std::atomic_bool *done = nullptr);

    void on_actionBus_devices_triggered();
    void on_actionMemory_viewer_triggered();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    bool eventFilter(QObject *receiver, QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private slots:
    void on_actionPen_triggered();
    void on_actionMouse_triggered();
    void on_actionTablet_triggered();
    void on_actionTablet_Crosshair_triggered();

private slots:
    void on_actionCursor_Puck_triggered();

    void on_actionACPI_Shutdown_triggered();
    void on_actionPower_off_triggered();

private slots:
    void on_actionShow_non_primary_monitors_triggered();

    void on_actionOpen_screenshots_folder_triggered();

    void on_actionOpen_printer_tray_triggered();

    void on_actionApply_fullscreen_stretch_mode_when_maximized_triggered(bool checked);

    void on_actionCGA_composite_settings_triggered();

private:
    void setupFrontPanel();
    void updateFrontPanel(bool off);
    class QLabel *powerScreen = nullptr;
    class QTimer *coastTimer = nullptr;
    QAction *frontPower = nullptr;
    QAction *liveBoard = nullptr;
    QString managerTarget;
    int managerRow = 0;
    Ui::MainWindow                *ui;
    std::unique_ptr<VideoOutputRouter> videoOutput;
    QList<QAction *> recordingActions;
    std::unique_ptr<MachineStatus> status;
    std::shared_ptr<MediaMenu>     mm;
    QByteArray                    appliedVideoInputFfmpegPath;
    QMenu                         *dynarecMenu  = nullptr;
    QActionGroup                  *midiOutGroup = nullptr;
    QActionGroup                  *mainMonitorActions = nullptr;
    // Blit workers read monitor-to-window bindings while the GUI can swap them.
    std::shared_mutex             monitorRoutingMutex;
    // The window that holds the mouse capture: the main window's renderer or a
    // secondary monitor window that accepts guest input.
    QPointer<RendererStack>       captureRenderer;
    RendererStack                *inputRendererForCapture() const;
    MidiLcdWindow                 *midiLcd      = nullptr;
    SoftKeyboardWindow            *softKeyboard = nullptr;
    class PcCardMenu              *pcCardMenu   = nullptr;

    bool hasKanaLock();
    bool confirmHardReset();
    bool hasLockLeds();
    void refreshMidiOutMenu();
    void switchMidiOut(int device, int port = -1);
    void showMidiLcd(bool show);
    void showSoftKeyboard(bool show);
    void updateShortcuts();
    void updateMenuKeyboardState();
    void updatePowerOffAction();
    void refreshDisplayRatioActions();
    void updateMainMonitorMenu();
    void updateSecondaryMonitorsMenu();
    /* Show a secondary monitor window, restoring its geometry, or hide it. */
    void showSecondaryWindow(RendererStack *window, bool shown);
    void setMainWindowMonitor(int id, int closingId = -1);
    void updateSecondaryInput(RendererStack *renderer);
    /* Fullscreen puts each monitor window on the host screen of its number. */
    QScreen *hostScreenForMonitor(int id) const;
    void     updateSecondaryFullscreen();
    void repaintPausedMonitor(RendererStack *renderer);
    void processKeyboardInput(bool down, uint32_t keycode);
#ifdef Q_OS_MACOS
    uint32_t last_modifiers = 0;
    void     processMacKeyboardInput(bool down, const QKeyEvent *event);
#endif

    /* If main window should send keyboard input */
    bool send_keyboard_input = true;
    bool shownonce           = false;
    bool resizableonce       = false;
    bool vnc_enabled         = false;

    /* -1 until the menu keyboard state has been initialized. */
    int menu_keyboard_state = -1;

    /* Full screen ON and OFF signals */
    bool fs_on_signal  = false;
    bool fs_off_signal = false;

    /* Reload the renderers after closing renderer options dialog. */
    bool reload_renderers = false;

    /* Mouse capture state before showing fullscreen UI */
    bool mouse_was_captured = false;

    /* Whether the built-in 86Box VM manager supervises this machine, as
       opposed to another manager or none */
    bool vmm_supervised = false;

    friend class SpecifyDimensions;
    friend class RendererCommon;
    friend class RendererStack;         // For UI variable access by non-primary renderer windows.
    friend class WindowsRawInputFilter; // Needed to reload renderers on style sheet changes.

    QString toolbar_text;
    QLabel *toolbar_label, *caps_label, *scroll_label, *num_label, *kana_label;
    QIcon   caps_icon, scroll_icon, num_icon, kana_icon;
    QIcon   caps_icon_off, scroll_icon_off, num_icon_off, kana_icon_off;

    bool isNonPause     = false;
    bool window_blocked = false;

    bool skip_exit_confirmation = false;
};

#endif // QT_MAINWINDOW_HPP
