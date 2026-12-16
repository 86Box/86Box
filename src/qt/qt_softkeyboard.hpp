#ifndef QT_SOFTKEYBOARD_HPP
#define QT_SOFTKEYBOARD_HPP

#include <QPushButton>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <cstdint>

extern "C" {
#include <86box/device.h>
#include <86box/keyboard.h>
#include <86box/m_pc98.h>
}

class QComboBox;
class QGridLayout;
class QLabel;

enum class SoftKeyKind {
    Normal,
    Modifier,
    Lock,          /* Mechanical latching lock key (e.g. PC-98 CAPS / KANA) */
    MomentaryLock  /* Momentary lock key whose indicator reflects live LED state (AT/PS/2/XT) */
};

enum SoftLedMask : unsigned {
    SoftLedNone   = 0u,
    SoftLedNum    = 1u << 0,
    SoftLedCaps   = 1u << 1,
    SoftLedScroll = 1u << 2,
    SoftLedKana   = 1u << 3
};

/* Script used by a layout's legends, to pick a font that renders them correctly */
enum class SoftKeyScript {
    Latin,
    Japanese,
    Korean
};

struct SoftKeySpec {
    int         col;
    int         row;
    int         colSpan;
    int         rowSpan;
    uint16_t    scan;
    SoftKeyKind kind;
    bool        isDuplicateVisual;
    const char *name;
    const char *label;
};

struct SoftLayoutSpec {
    int                  totalCols    = 0;
    int                  gapRow       = -1;
    unsigned             ledMask      = SoftLedNone;
    bool                 kanaKatakana = false;
    SoftKeyScript        script       = SoftKeyScript::Latin;
    QVector<SoftKeySpec> keys;
};

void    buildSoftKeyboardLayout(int layout, SoftLayoutSpec &out);
QString softKeyboardLayoutName(int layout);

class SoftKeyboardWindow;

class SoftKeyButton : public QPushButton {
    Q_OBJECT

public:
    SoftKeyButton(int keyIndex, SoftKeyboardWindow *owner, QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    void  fitFont(int basePixelSize, bool bold);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QRect labelRect() const;

    int                 index;
    SoftKeyboardWindow *window;
    int                 lastBasePx = 11;
    bool                lastBold   = false;
};

class SoftKeyboardWindow : public QWidget {
    Q_OBJECT

public:
    explicit SoftKeyboardWindow(QWidget *parent = nullptr);
    ~SoftKeyboardWindow() override;

    void saveSettings();
    void releaseAllKeys();
    void syncMachine();

signals:
    void visibilityChanged(bool visible);

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    friend class SoftKeyButton;

    void onKeyMousePress(int index, QMouseEvent *event);
    void onKeyMouseRelease(int index, QMouseEvent *event);
    void onKeyDoubleClick(int index, QMouseEvent *event);
    void showContextMenu(const QPoint &globalPos, int keyIndex);

    void poll();
    bool isPc98Machine() const;
    int  effectiveLayout() const;
    void populateLayoutCombo();
    void rebuildButtons();
    int  computeBaseFontPx() const;
    void updateButtonFonts();
    void updateButtonStates();
    void updateLedLabels();
    void setOnTop(bool enable);
    void setLayoutSelection(int layout);
    void sendKeyDown(int index);
    void sendKeyUp(int index);
    void releaseStickyModifiers();
    void toggleKeyLock(int index);

    QTimer                   timer;
    QComboBox               *layoutCombo   = nullptr;
    QPushButton             *releaseAllBtn = nullptr;
    QLabel                  *ledNum        = nullptr;
    QLabel                  *ledCaps       = nullptr;
    QLabel                  *ledScroll     = nullptr;
    QLabel                  *ledKana       = nullptr;
    QWidget                 *gridHost      = nullptr;
    QGridLayout             *gridLayout    = nullptr;
    QVector<SoftKeyButton *> buttons;
    SoftLayoutSpec           spec;

    pc98_kbd_state_t      pc98State = {};
    keyboard_soft_state_t kbdState  = {};
    bool                  pc98Mode  = false;
    int                   selectedLayout = KBD_SOFT_AUTO;
    int                   builtLayout    = KBD_SOFT_AUTO;
    bool                  onTop          = false;
    int                   pressedKey     = -1;
    int                   keyRowCount    = 6;
    bool                  hasSavedSize   = false;
    QSet<int>             stickyKeys;
    QSet<int>             lockedKeys;
};

#endif // QT_SOFTKEYBOARD_HPP
